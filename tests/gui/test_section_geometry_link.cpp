/**
 * @file      test_section_geometry_link.cpp
 * @brief     POLYGON conduits across the GUI: the shape table, the Properties cell, the Attribute
 *            Table, the link editor dialog, the Section View, the profile depth, and Save; and the
 *            link editor's cross-section draft (Apply, Revert, Close, one Undo step per Apply).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Issue #15 Phase 5a and 5b. Opens tests/gui/data/section_geometry/polygon_links.inp; the Save case
 * writes section_geometry/link_saved_out.inp under SWMMVIS_GUI_TEST_DATA, for review; the Section
 * View's results case runs section_view_results.inp into section_view_results_out.rpt / .out there.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "core/unitsystem.h"
#include "curve/curveprovider.h"
#include "curve/curveregistry.h"
#include "layers/swmmmodellayer.h"
#include "layers/swmmresultslayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "selection/selectionmanager.h"
#include "section_gis_dialog_driver.h"
#include "section_gis_fixture.h"
#include "sectiongeometry/sectionboundaryio.h"
#include "sectiongeometry/sectiongeometryprovider.h"
#include "sectiongeometry/sectiongeometryregistry.h"
#include "street/streetprovider.h"
#include "street/streetregistry.h"
#include "transect/transectprovider.h"
#include "transect/transectregistry.h"
#include "ui/editors/comprehensiveeditorregistry.h"
#include "ui/editors/dataobjectdraftsession.h"
#include "ui/panels/swmmobjecttreemodel.h"
#include "ui/models/sectionvertextablemodel.h"
#include "ui/dialogs/curveeditordialog.h"
#include "ui/dialogs/dialoglayoutpersistence.h"
#include "ui/dialogs/linkcompoundeditdialog.h"
#include "ui/dialogs/streeteditordialog.h"
#include "ui/panels/attributetablepanel.h"
#include "ui/panels/dataobjectattributetablemodel.h"
#include "ui/panels/sectionviewpanel.h"
#include "ui/panels/swmmattributetablemodel.h"
#include "ui/properties/linkcompoundeditref.h"
#include "ui/properties/swmmlinkpropertyadapter.h"
#include "ui/properties/xsectshapegeom.h"
#include "ui/sectionview/sectiondepthscrubber.h"
#include "ui/sectionview/sectiongeometrycanvas.h"
#include "ui/sectionview/sectiongeometryeditor.h"
#include "ui/sectionview/parametricsection.h"
#include "ui/sectionview/sectionmodelbuilders.h"
#include "ui/sectionview/sectionpreviewwidget.h"
#include "ui/sectionview/sectionstatusstrip.h"
#include "ui/sectionview/shapepoints.h"
#include "ui/sectionview/streetsection.h"
#include "ui/sectionview/transectpoints.h"
#include "ui/sectionview/xsectsampler.h"
#include "ui/widgets/labeledcontrols.h"
#include "ui/widgets/sectionpropertieschartview.h"

#include <openswmm/engine/openswmm_edit.h>
#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_infrastructure.h>
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_tables.h>
#include <openswmm/engine/openswmm_xsect.h>

#include <QAction>
#include <QApplication>
#include <QChartView>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QDoubleSpinBox>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsTextItem>
#include <QHeaderView>
#include <QLabel>
#include <QLineSeries>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableView>
#include <QTest>
#include <QTimer>
#include <QUndoStack>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

using openswmmvis::sectionview::DiagramDim;
using openswmmvis::sectionview::DiagramPoly;
using openswmmvis::sectionview::DiagramRole;
using openswmmvis::sectionview::DiagramUnits;
using openswmmvis::sectionview::SectionDiagramModel;
using openswmmvis::sectionview::SectionGeometryEditor;
using openswmmvis::ui::DataObjectDraftFooter;
using openswmmvis::ui::DataObjectDraftSession;

namespace
{

QString dataPath(const QString &name)
{
    const QString dir = qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."));
    return QDir(dir).filePath(QStringLiteral("section_geometry/") + name);
}

std::unique_ptr<SWMMModelLayer> openLayer(const QString &path)
{
    auto layer = std::make_unique<SWMMModelLayer>(path);
    QList<QString> warnings, errors;
    if (!layer->loadModel(warnings, errors)) {
        qWarning() << errors;
        return {};
    }
    return layer;
}

//! A link's section as the engine reports it, with the curve by name.
struct Section {
    int shape = -1;
    double g[4]{};
    int barrels = 0;
    QString curve;
    bool operator==(const Section &o) const
    {
        return shape == o.shape && g[0] == o.g[0] && g[1] == o.g[1] && g[3] == o.g[3] &&
               barrels == o.barrels && curve == o.curve;
    }
};

Section section(SWMM_Engine e, const char *link)
{
    Section s;
    const int i = swmm_link_index(e, link);
    swmm_link_get_xsect(e, i, &s.shape, &s.g[0], &s.g[1], &s.g[2], &s.g[3]);
    swmm_link_get_barrels(e, i, &s.barrels);
    if (s.shape == SWMM_XSECT_POLYGON && s.g[2] >= 0)
        s.curve = QString::fromUtf8(swmm_table_id(e, int(std::lround(s.g[2]))));
    if (s.shape == SWMM_XSECT_CUSTOM && s.g[1] >= 0) // CUSTOM's geom2 is its shape curve
        s.curve = QString::fromUtf8(swmm_table_id(e, int(std::lround(s.g[1]))));
    return s;
}

QModelIndex field(SWMMAttributeTableModel &model, const QString &name, const QString &setter)
{
    const auto specs = model.columnSpecs();
    for (int c = 0; c < specs.size(); ++c)
        if (specs[c].setter == setter)
            return model.index(model.rowForName(name), c);
    return {};
}

bool applyField(SWMMAttributeTableModel &model, const QString &name, const QString &setter,
                const QVariant &value, QUndoStack *undo, QString *error = nullptr)
{
    const QModelIndex index = field(model, name, setter);
    if (!index.isValid())
        return false;
    return model.applyScalarEdits({name}, {{model.columnSpecs()[index.column()].key, value}}, undo,
                                  error);
}

const DiagramPoly *conduitPoly(const SectionDiagramModel &m)
{
    for (const DiagramPoly &p : m.polys)
        if (p.role == DiagramRole::Conduit)
            return &p;
    return nullptr;
}

bool near(double a, double b, double tol = 1e-9)
{
    return std::abs(a - b) <= tol;
}

bool hasPointNear(const QPolygonF &pts, const QPointF &q)
{
    for (const QPointF &p : pts)
        if (near(p.x(), q.x()) && near(p.y(), q.y()))
            return true;
    return false;
}

double fullDepth(SWMM_Engine e, int link)
{
    SWMM_XSect h = nullptr;
    if (swmm_link_create_xsect(e, link, &h) != SWMM_OK)
        return -1.0;
    double y = 0, a = 0, r = 0, w = 0, s = 0, am = 0;
    swmm_xsect_full_properties(h, &y, &a, &r, &w, &s, &am);
    swmm_xsect_free(h);
    return y;
}

//! The bank stations of transect \p transect as the engine holds them, or (NaN, NaN).
std::pair<double, double> engineBanks(SWMM_Engine e, const char *transect)
{
    double left = 0.0, right = 0.0;
    if (swmm_transect_get_bank_stations(e, swmm_transect_index(e, transect), &left, &right) !=
        SWMM_OK)
        return {std::nan(""), std::nan("")};
    return {left, right};
}

//! The elevation of station \p i of transect \p transect as the engine holds it.
double engineStationElevation(SWMM_Engine e, const char *transect, int i)
{
    double station = 0.0, elevation = 0.0;
    if (swmm_transect_get_station(e, swmm_transect_index(e, transect), i, &station, &elevation) !=
        SWMM_OK)
        return std::nan("");
    return elevation;
}

//! Point \p i of table \p curve as the engine holds it.
QPointF tablePoint(SWMM_Engine e, const char *curve, int i)
{
    double x = 0.0, y = 0.0;
    swmm_table_get_point(e, swmm_table_index(e, curve), i, &x, &y);
    return {x, y};
}

//! Full area of link \p link's section as the engine built it, or -1.
//! The engine's curb height of street \p street.
double engineCurbHeight(SWMM_Engine e, const char *street)
{
    double curb = -1.0;
    swmm_street_get_params(e, swmm_street_index(e, street), nullptr, &curb, nullptr, nullptr,
                           nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    return curb;
}

double fullArea(SWMM_Engine e, const char *link)
{
    SWMM_XSect h = nullptr;
    if (swmm_link_create_xsect(e, swmm_link_index(e, link), &h) != SWMM_OK)
        return -1.0;
    double y = 0, a = 0, r = 0, w = 0, s = 0, am = 0;
    swmm_xsect_full_properties(h, &y, &a, &r, &w, &s, &am);
    swmm_xsect_free(h);
    return a;
}

int shapeRow(QListWidget *list, int shape)
{
    for (int i = 0; i < list->count(); ++i)
        if (list->item(i)->data(Qt::UserRole).toInt() == shape)
            return i;
    return -1;
}

DataObjectDraftFooter *draftFooter(QWidget &dialog)
{
    return dialog.findChild<DataObjectDraftFooter *>(QStringLiteral("xsectDraftFooter"));
}

//! Press the editor's Apply. False when there is no footer or nothing to apply.
bool applyDraft(QWidget &dialog)
{
    DataObjectDraftFooter *footer = draftFooter(dialog);
    if (!footer || !footer->applyButton()->isEnabled())
        return false;
    footer->applyButton()->click();
    return true;
}

SectionGeometryEditor *geometryEditor(QWidget &dialog)
{
    return dialog.findChild<SectionGeometryEditor *>(QStringLiteral("xsectGeometryEditor"));
}

//! The editor's vertex table (X, Y, Bulge, ...), or null.
QPushButton *convertButton(QWidget &dialog)
{
    return dialog.findChild<QPushButton *>(QStringLiteral("xsectConvertToPolygon"));
}

QLabel *convertNote(QWidget &dialog)
{
    return dialog.findChild<QLabel *>(QStringLiteral("xsectConvertNote"));
}

//! Full depth of the section the geometry editor shows, or -1.
double editorDepth(QWidget &dialog)
{
    auto *editor = dialog.findChild<SectionGeometryEditor *>(QStringLiteral("xsectGeometryEditor"));
    openswmmvis::sectiongeometry::SectionFullProperties full;
    return editor && editor->source() && editor->source()->fullProperties(&full) ? full.depth
                                                                                 : -1.0;
}

int currentShape(QWidget &dialog)
{
    auto *list = dialog.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    return list && list->currentItem() ? list->currentItem()->data(Qt::UserRole).toInt() : -1;
}

QAbstractItemModel *vertexTable(QWidget &dialog)
{
    auto *view = dialog.findChild<QTableView *>(QStringLiteral("sectionVertexTable"));
    return view ? view->model() : nullptr;
}

double tableValue(QAbstractItemModel *table, int row, int column)
{
    return table->index(row, column).data(Qt::EditRole).toDouble();
}

//! Vertex \p i of curve \p curve as the engine holds it.
QPointF curveVertex(SWMM_Engine e, const char *curve, int i)
{
    double x = 0, y = 0, b = 0;
    swmm_curve_get_vertex(e, swmm_table_index(e, curve), i, &x, &y, &b);
    return {x, y};
}

//! Move vertex \p i of curve \p curve in the engine alone: a change made elsewhere, unannounced.
bool moveCurveVertex(SWMM_Engine e, const char *curve, int i, double x, double y)
{
    const int idx = swmm_table_index(e, curve);
    int n = 0;
    if (swmm_table_get_point_count(e, idx, &n) != SWMM_OK || i < 0 || i >= n)
        return false;
    QVector<double> xs(n), ys(n), bs(n);
    for (int j = 0; j < n; ++j)
        swmm_curve_get_vertex(e, idx, j, &xs[j], &ys[j], &bs[j]);
    xs[i] = x;
    ys[i] = y;
    return swmm_curve_set_vertices(e, idx, xs.data(), ys.data(), bs.data(), n) == SWMM_OK;
}

//! Answer the next message box with the button labeled \p buttonText; \p seen says it came.
void answerNextPrompt(const QString &buttonText, bool *seen)
{
    QTimer::singleShot(0, [buttonText, seen] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box)
            return;
        for (auto *button : box->buttons())
            if (button->text().remove(QLatin1Char('&')) == buttonText) {
                *seen = true;
                button->click();
                return;
            }
        box->reject();
    });
}

//! Press \p w's left button at \p from, move through the midpoint to \p to, release.
//! The texts of \p chart that Qt Charts cut short to fit ("..." at the end), as they are drawn.
QStringList elidedChartText(QChartView *chart)
{
    QStringList cut;
    for (QGraphicsItem *item : chart->scene()->items()) {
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

//! The columns of \p view narrower than their header's text, as "header: width < hint".
QStringList narrowColumns(QTableView *view)
{
    QStringList narrow;
    const QHeaderView *header = view->horizontalHeader();
    for (int i = 0; i < header->count(); ++i) {
        if (header->isSectionHidden(i) || header->sectionSize(i) >= header->sectionSizeHint(i))
            continue;
        narrow << QStringLiteral("%1: %2 < %3")
                      .arg(view->model()->headerData(i, Qt::Horizontal).toString())
                      .arg(header->sectionSize(i))
                      .arg(header->sectionSizeHint(i));
    }
    return narrow;
}

void dragOn(QWidget *w, const QPointF &from, const QPointF &to)
{
    const auto send = [w](QEvent::Type type, const QPointF &at, Qt::MouseButton button,
                          Qt::MouseButtons buttons) {
        QMouseEvent ev(type, at, w->mapToGlobal(at), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(w, &ev);
    };
    send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, (from + to) / 2.0, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
}

} // namespace

class TestSectionGeometryLink : public QObject
{
    Q_OBJECT

private slots:
    void shapeTableKnowsPolygon();
    void summariesNameTheCurve();
    void depthComesFromTheSection();
    void sectionViewDrawsTheBoundary();
    void tableEditsKeepThePolygon();
    void dialogShowsAndEditsThePolygon();
    void dialogSwitchesAConduitToPolygon();
    void dialogHoldsTheSectionUntilApply();
    void dialogApplyKeepsValuesNotEdited();
    void dialogAppliesATransectByName();
    void layerFollowsASavedCurve();
    void editorReplacesThePreviewForAPolygon();
    void editorTableAndDrawingShareTheSelection();
    void editorEditsAreOneApply();
    void editorRefusesAnInvalidBoundary();
    void editorKeepsEachCurvesDraft();
    void editorApplyTakesACellBeingTyped();
    void convertFreezesTheShapeIntoANewCurve();
    void convertAppliesAsOneUndoStep();
    void convertNamesAroundTakenNamesAndReverts();
    void convertTakesTheDraftsTransectOrStreet();
    void convertSaysWhenTheEngineCannotDrawIt();
    void convertOverlaysTheReplacedShape();
    void transectPreviewAppliesTheMultiplier();
    void convertScalesTheTransectsBanks();
    void saveAndReopenKeepThePolygons();
    void customConduitKeepsItsShape();
    void customConduitFromTheGallery();
    void trapezoidBecomesCustom();
    void tableEditsKeepTheShapeCurve();
    void convertTakesACustomShape();
    void curvePickersFollowTheModel();
    void editorShowsAParametricShape();
    void propertiesTabHasRoomAtTheDefaultSize();
    void editorFitsItsTextAtTheDefaultSize();
    void editorHandlesDragTheGeomBoxes();
    void editorEditsTheTransect();
    void transectDraftsFollowTheModelUntilEdited();
    void editorDragsTheTransectsBanks();
    void editorEditsTheShapeCurve();
    void shapeCurveDraftsFollowTheModelUntilEdited();
    void curvesEditorRebuildsCustomConduits();
    void editorEditsTheStreet();
    void streetDraftsFollowTheModelUntilEdited();
    void streetEditorsRebuildTheirConduits_data();
    void streetEditorsRebuildTheirConduits();
    void streetSaveLeavesTheRebuildToTheEngine();
    void dataTabListsTheBoundaries();
    void dataTabDetailsSkipTheBoundaries();
    void curveEditorListsTheBoundaries();
    void exportWritesEveryOutline();
    void gisImportOpensTheChannel();
    void objectBrowserListsTheBoundaries();
    void sectionViewDrawsLinksOnTheReadOnlyCanvas();
    void sectionViewFollowsTheLinkAndItsSource();
    void sectionViewFillsToTheRunsDepth();
};

void TestSectionGeometryLink::shapeTableKnowsPolygon()
{
    using namespace openswmmvis;
    QCOMPARE(xsectShapeName(SWMM_XSECT_POLYGON), QStringLiteral("POLYGON"));
    QCOMPARE(xsectGeomLabel(SWMM_XSECT_POLYGON, 1), QStringLiteral("Scale"));
    QCOMPARE(xsectGeomLabel(SWMM_XSECT_POLYGON, 2), QStringLiteral("Open channel"));
    QCOMPARE(xsectGeomLabel(SWMM_XSECT_POLYGON, 3), QStringLiteral("XPOLYGON curve (index)"));
    QVERIFY(xsectGeomLabel(SWMM_XSECT_POLYGON, 4).isEmpty());
    // The flag and the curve index are set through the editor, never as a typed number.
    QVERIFY(!xsectGeomIsPickerIndex(SWMM_XSECT_POLYGON, 1));
    QVERIFY(xsectGeomIsPickerIndex(SWMM_XSECT_POLYGON, 2));
    QVERIFY(xsectGeomIsPickerIndex(SWMM_XSECT_POLYGON, 3));
    QVERIFY(regulatorXsectAllowed(SWMM_LINK_CONDUIT, SWMM_XSECT_POLYGON));
    QVERIFY(!regulatorXsectAllowed(SWMM_LINK_ORIFICE, SWMM_XSECT_POLYGON));
    QVERIFY(!regulatorXsectAllowed(SWMM_LINK_WEIR, SWMM_XSECT_POLYGON));
}

void TestSectionGeometryLink::summariesNameTheCurve()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();

    SWMMAttributeTableModel table;
    table.setSource(layer.get(), SWMMModelLayer::CatConduits);
    const auto tableSummary = [&](const char *link) {
        return field(table, QString::fromLatin1(link), QStringLiteral("link_xsect_ref"))
            .data(Qt::EditRole)
            .value<LinkCompoundEditRef>()
            .summary;
    };
    const auto cellSummary = [&](const char *link) {
        SWMMLinkPropertyAdapter adapter(e, QString::fromLatin1(link));
        adapter.setModelLayer(layer.get());
        return adapter.xsectionRef().summary;
    };
    const auto dialogSummary = [&](const char *link) {
        SWMMLinkPropertyAdapter adapter(e, QString::fromLatin1(link));
        adapter.setModelLayer(layer.get());
        LinkCompoundEditDialog dlg(adapter.xsectionRef());
        auto *label = dlg.findChild<QLabel *>(QStringLiteral("xsectSummary"));
        return label ? label->text() : QStringLiteral("(no summary label)");
    };

    for (const auto &[link, expected] :
         {std::pair{"C1", "POLYGON (PCIRC)"}, std::pair{"C2", "POLYGON (PCHAN, scale 0.5)"},
          std::pair{"C5", "CUSTOM (3, SH1)"}}) {
        QCOMPARE(cellSummary(link), QString::fromUtf8(expected));
        QCOMPARE(tableSummary(link), QString::fromUtf8(expected));
        QCOMPARE(dialogSummary(link), QString::fromUtf8(expected));
    }

    // The engine keeps a curve a link uses (HydroCouple/openswmm.engine#325), so C1 still names
    // its curve after a delete of it.
    QCOMPARE(swmm_table_delete(e, swmm_table_index(e, "PCIRC"), nullptr), SWMM_ERR_DEPENDENCY);
    QCOMPARE(section(e, "C1").shape, int(SWMM_XSECT_POLYGON));
    QCOMPARE(cellSummary("C1"), QStringLiteral("POLYGON (PCIRC)"));
    QCOMPARE(tableSummary("C1"), QStringLiteral("POLYGON (PCIRC)"));
    QCOMPARE(dialogSummary("C1"), QStringLiteral("POLYGON (PCIRC)"));
}

void TestSectionGeometryLink::depthComesFromTheSection()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    namespace sv = openswmmvis::sectionview;

    // C1: a 1.2 m circle at scale 1; C2: a 4.8 m channel at scale 0.5; C4: 2 m tall.
    for (const auto &[link, depth, open] :
         {std::tuple{"C1", 1.2, false}, std::tuple{"C2", 2.4, true},
          std::tuple{"C4", 2.0, false}}) {
        const int i = swmm_link_index(e, link);
        const Section s = section(e, link);
        QVERIFY2(near(fullDepth(e, i), depth, 1e-9), link);

        bool openTop = !open;
        const double y =
            sv::linkFullDepth(e, i, s.shape, s.g[0], s.g[1], s.g[2], s.g[3], true, &openTop);
        QVERIFY2(near(y, fullDepth(e, i)),
                 qPrintable(QStringLiteral("%1 depth %2").arg(link).arg(y)));
        QCOMPARE(openTop, open);

        const sv::SectionExtent ext =
            sv::linkSectionExtent(e, i, s.shape, s.g[0], s.g[1], s.g[2], s.g[3], true);
        QVERIFY2(near(ext.depth, fullDepth(e, i)), link);
        QCOMPARE(ext.openTop, open);
    }
}

void TestSectionGeometryLink::sectionViewDrawsTheBoundary()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    DiagramUnits units;
    units.si = true;
    units.lengthLabel = QStringLiteral("m");

    for (const auto &[link, curve, width, height, open] :
         {std::tuple{"C1", "PCIRC", 1.2, 1.2, false}, std::tuple{"C2", "PCHAN", 2.4, 2.4, true},
          std::tuple{"C4", "PASYM", 2.0, 2.0, false}}) {
        const SectionDiagramModel m =
            openswmmvis::sectionview::buildLinkSection(e, swmm_link_index(e, link), units);
        QVERIFY2(m.emptyText.isEmpty(), qPrintable(m.emptyText));
        QCOMPARE(m.subtitle, QStringLiteral("POLYGON — %1").arg(QString::fromLatin1(curve)));
        const DiagramPoly *body = conduitPoly(m);
        QVERIFY2(body, link);
        const QRectF b = body->pts.boundingRect();
        QVERIFY2(near(b.width(), width) && near(b.height(), height),
                 qPrintable(QStringLiteral("%1 %2 x %3").arg(link).arg(b.width()).arg(b.height())));
        QVERIFY2(near(b.top(), 0.0) && near(b.center().x(), 0.0), link); // invert at 0, centered
        QCOMPARE(body->openTop, open);

        bool depthDim = false;
        for (const DiagramDim &d : m.dims)
            depthDim |= near(std::abs(d.to.y() - d.from.y()), height) && near(d.from.x(), d.to.x());
        QVERIFY2(depthDim, link);
    }

    // The drawing is the boundary itself, not a width-of-depth outline mirrored about the
    // centerline: PASYM's tall left wall ends at (-1, 2), where a mirrored outline has its apex.
    const SectionDiagramModel asym =
        openswmmvis::sectionview::buildLinkSection(e, swmm_link_index(e, "C4"), units);
    QVERIFY(hasPointNear(conduitPoly(asym)->pts, QPointF(-1.0, 2.0)));
    QVERIFY(!hasPointNear(conduitPoly(asym)->pts, QPointF(0.0, 2.0)));

    // An open channel's open element is the one the diagram leaves unstroked: the seam between
    // the middle two points (sectiondiagram.cpp), here PCHAN's two bank tops.
    const SectionDiagramModel chan =
        openswmmvis::sectionview::buildLinkSection(e, swmm_link_index(e, "C2"), units);
    const QPolygonF &pts = conduitPoly(chan)->pts;
    const int mid = int(pts.size()) / 2;
    QVERIFY(mid > 0);
    const QPointF a = pts.at(mid - 1), b = pts.at(mid);
    QVERIFY2(near(a.y(), 2.4) && near(b.y(), 2.4) && near(std::abs(a.x() - b.x()), 2.4),
             qPrintable(QStringLiteral("seam (%1, %2) - (%3, %4)")
                            .arg(a.x())
                            .arg(a.y())
                            .arg(b.x())
                            .arg(b.y())));
}

void TestSectionGeometryLink::tableEditsKeepThePolygon()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMAttributeTableModel table;
    table.setSource(layer.get(), SWMMModelLayer::CatConduits);
    QUndoStack undo;
    const Section start = section(e, "C1");
    QCOMPARE(start.curve, QStringLiteral("PCIRC"));

    QString error;
    QVERIFY2(applyField(table, "C1", "link_barrels", 2, &undo, &error), qPrintable(error));
    Section s = section(e, "C1");
    QCOMPARE(s.barrels, 2);
    QCOMPARE(s.shape, int(SWMM_XSECT_POLYGON));
    QCOMPARE(s.curve, QStringLiteral("PCIRC"));
    undo.undo();
    QVERIFY(section(e, "C1") == start);

    QVERIFY2(applyField(table, "C1", "link_xsect_geom1", 2.0, &undo, &error), qPrintable(error));
    s = section(e, "C1");
    QCOMPARE(s.g[0], 2.0);
    QCOMPARE(s.curve, QStringLiteral("PCIRC"));

    // Deleting a curve listed before PCIRC moves it down one index; Undo still finds it by name.
    const int before = swmm_table_index(e, "PCIRC");
    QCOMPARE(swmm_table_delete(e, swmm_table_index(e, "FIRST"), nullptr), SWMM_OK);
    QVERIFY(swmm_table_index(e, "PCIRC") != before);
    undo.undo();
    s = section(e, "C1");
    QCOMPARE(s.g[0], 1.0);
    QCOMPARE(s.curve, QStringLiteral("PCIRC"));

    // The flag and the curve are not typed numbers, and a polygon needs a curve.
    const Section c1 = section(e, "C1");
    QVERIFY(!applyField(table, "C1", "link_xsect_geom3", 1.0, &undo, &error));
    QVERIFY(!applyField(table, "C1", "link_xsect_geom2", 1.0, &undo, &error));
    QVERIFY(section(e, "C1") == c1);
    const Section c3 = section(e, "C3");
    QVERIFY(!applyField(table, "C3", "link_xsect_shape", int(SWMM_XSECT_POLYGON), &undo, &error));
    QVERIFY2(error.contains(QStringLiteral("cross-section picker")), qPrintable(error));
    QVERIFY(section(e, "C3") == c3);
    const QVariantList disabled =
        field(table, QStringLiteral("C3"), QStringLiteral("link_xsect_shape"))
            .data(openswmmvis::kDisabledEnumValuesRole)
            .toList();
    QVERIFY(disabled.contains(int(SWMM_XSECT_POLYGON)));

    // Leaving POLYGON for a numeric shape starts from the polygon's own depth and width, not
    // from its scale and open flag; Undo brings the polygon back.
    QVERIFY2(
        applyField(table, "C1", "link_xsect_shape", int(SWMM_XSECT_RECT_CLOSED), &undo, &error),
        qPrintable(error));
    s = section(e, "C1");
    QCOMPARE(s.shape, int(SWMM_XSECT_RECT_CLOSED));
    QVERIFY2(near(s.g[0], 1.2) && near(s.g[1], 1.2) && s.g[2] == 0.0 && s.g[3] == 0.0,
             qPrintable(QStringLiteral("%1 x %2").arg(s.g[0]).arg(s.g[1])));
    undo.undo();
    QVERIFY(section(e, "C1") == c1);
}

void TestSectionGeometryLink::dialogShowsAndEditsThePolygon()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C1"));
    adapter.setModelLayer(layer.get());
    const Section start = section(e, "C1");

    {
        LinkCompoundEditDialog dlg(adapter.xsectionRef());
        auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
        QVERIFY(list && list->currentItem());
        QCOMPARE(list->currentItem()->data(Qt::UserRole).toInt(), int(SWMM_XSECT_POLYGON));
        auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"));
        QVERIFY(curve);
        QCOMPARE(curve->currentText(), QStringLiteral("PCIRC"));
        QVERIFY(curve->isVisibleTo(&dlg));
        auto *scale = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"));
        QCOMPARE(scale->value(), 1.0);
        QVERIFY(scale->isVisibleTo(&dlg));
        auto *open = dlg.findChild<QCheckBox *>(QStringLiteral("xsectOpenChannel"));
        QVERIFY(open);
        QVERIFY(!open->isChecked());
        QVERIFY(open->isVisibleTo(&dlg));
        for (const char *name : {"xsectGeom2", "xsectGeom3", "xsectGeom4"})
            QVERIFY2(!dlg.findChild<QDoubleSpinBox *>(QLatin1String(name))->isVisibleTo(&dlg),
                     name);
        auto *preview = dlg.findChild<openswmmvis::sectionview::SectionPreviewWidget *>(
            QStringLiteral("xsectionPreview"));
        QVERIFY(preview && conduitPoly(preview->model()));
        QVERIFY(near(conduitPoly(preview->model())->pts.boundingRect().width(), 1.2));
    }
    QVERIFY2(section(e, "C1") == start, "opening and closing the editor changed the section");

    // Scale, curve and open flag are one draft: the preview follows it, the model does not
    // until Apply, and Apply is one Undo step.
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    QUndoStack *undo = canvas.undoStack();
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *scale = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"));
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"));
    auto *open = dlg.findChild<QCheckBox *>(QStringLiteral("xsectOpenChannel"));
    auto *preview = dlg.findChild<openswmmvis::sectionview::SectionPreviewWidget *>(
        QStringLiteral("xsectionPreview"));

    scale->setValue(1.5);
    QVERIFY(near(conduitPoly(preview->model())->pts.boundingRect().width(), 1.8));
    curve->setCurrentText(QStringLiteral("PCHAN"));
    open->setChecked(true);
    QVERIFY2(section(e, "C1") == start, "an edit reached the model before Apply");

    QVERIFY(applyDraft(dlg));
    Section s = section(e, "C1");
    QCOMPARE(s.shape, int(SWMM_XSECT_POLYGON));
    QCOMPARE(s.g[0], 1.5);
    QCOMPARE(s.g[1], 1.0);
    QCOMPARE(s.curve, QStringLiteral("PCHAN"));
    QCOMPARE(undo->count(), 1);

    undo->undo();
    QVERIFY(section(e, "C1") == start);
    QCOMPARE(curve->currentText(), QStringLiteral("PCIRC"));
    QVERIFY(!open->isChecked());
    QCOMPARE(scale->value(), 1.0);
}

void TestSectionGeometryLink::dialogSwitchesAConduitToPolygon()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    const Section start = section(e, "C3");
    QCOMPARE(start.shape, int(SWMM_XSECT_CIRCULAR));

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"));
    auto *scale = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"));
    QVERIFY(list && curve && scale);
    QVERIFY(!curve->isVisibleTo(&dlg));

    // The POLYGON tile alone writes nothing: a polygon needs its curve. The diameter does not
    // become the scale.
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_POLYGON));
    QVERIFY(curve->isVisibleTo(&dlg));
    QVERIFY(curve->currentText().isEmpty());
    QCOMPARE(scale->value(), 1.0);
    QVERIFY(section(e, "C3") == start);

    // Without a curve, Apply is refused with the reason, and the draft is kept.
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(session);
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Rejected);
    QVERIFY2(session->message().contains(QStringLiteral("curve")), qPrintable(session->message()));
    QVERIFY(session->hasDraft());
    QVERIFY(section(e, "C3") == start);

    curve->setCurrentText(QStringLiteral("PASYM"));
    QVERIFY(section(e, "C3") == start);
    QVERIFY(applyDraft(dlg));
    const Section s = section(e, "C3");
    QCOMPARE(s.shape, int(SWMM_XSECT_POLYGON));
    QCOMPARE(s.g[0], 1.0);
    QCOMPARE(s.g[1], 0.0);
    QCOMPARE(s.curve, QStringLiteral("PASYM"));
    QVERIFY(near(fullDepth(e, swmm_link_index(e, "C3")), 2.0));
}

void TestSectionGeometryLink::dialogHoldsTheSectionUntilApply()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    QUndoStack *undo = canvas.undoStack();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    const Section start = section(e, "C3");

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    DataObjectDraftFooter *footer = draftFooter(dlg);
    QVERIFY2(footer, "a conduit's cross-section page has no Apply / Revert / Close footer");
    QVERIFY(!dlg.findChild<QDialogButtonBox *>());
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    auto *diameter = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"));
    auto *barrels = dlg.findChild<QSpinBox *>(QStringLiteral("xsectBarrels"));
    auto *preview = dlg.findChild<openswmmvis::sectionview::SectionPreviewWidget *>(
        QStringLiteral("xsectionPreview"));
    QVERIFY(session && diameter && barrels && preview);
    QVERIFY(!session->hasDraft());

    diameter->setValue(2.5);
    barrels->setValue(3);
    QVERIFY2(section(e, "C3") == start, "an edit reached the model before Apply");
    QCOMPARE(session->state(), DataObjectDraftSession::State::Unapplied);
    QVERIFY(near(conduitPoly(preview->model())->pts.boundingRect().width(), 2.5, 0.05));
    QCOMPARE(undo->count(), 0);

    QVERIFY(applyDraft(dlg));
    Section s = section(e, "C3");
    QCOMPARE(s.shape, int(SWMM_XSECT_CIRCULAR));
    QCOMPARE(s.g[0], 2.5);
    QCOMPARE(s.barrels, 3);
    QCOMPARE(undo->count(), 1);
    QCOMPARE(session->state(), DataObjectDraftSession::State::Applied);
    QVERIFY2(dlg.updatedSummary().contains(QStringLiteral("2.5")),
             qPrintable(dlg.updatedSummary()));

    // Undo takes both fields back in one step, and the page shows the model again.
    undo->undo();
    QVERIFY(section(e, "C3") == start);
    QCOMPARE(diameter->value(), 2.0);
    QCOMPARE(barrels->value(), 1);
    QVERIFY(!session->hasDraft());
    undo->redo();
    QCOMPARE(section(e, "C3").g[0], 2.5);
    QCOMPARE(diameter->value(), 2.5);

    // Revert drops the draft.
    diameter->setValue(4.0);
    QVERIFY(session->hasDraft());
    footer->revertButton()->click();
    QCOMPARE(diameter->value(), 2.5);
    QVERIFY(!session->hasDraft());
    QCOMPARE(section(e, "C3").g[0], 2.5);

    // A change made elsewhere while a draft is open is flagged, and the draft is kept.
    diameter->setValue(3.0);
    SWMMAttributeTableModel table;
    table.setSource(layer.get(), SWMMModelLayer::CatConduits);
    QString error;
    QVERIFY2(applyField(table, "C3", "link_barrels", 4, undo, &error), qPrintable(error));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Conflict);
    QCOMPARE(diameter->value(), 3.0);
    footer->revertButton()->click();
    QCOMPARE(barrels->value(), 4);
    QCOMPARE(diameter->value(), 2.5);

    // Closing with a draft asks; Discard leaves the model as it was.
    diameter->setValue(5.0);
    bool asked = false;
    answerNextPrompt(QStringLiteral("Discard"), &asked);
    dlg.reject();
    QVERIFY2(asked, "closing with unapplied changes did not ask");
    QCOMPARE(section(e, "C3").g[0], 2.5);
    QCOMPARE(undo->count(), 2);
}

void TestSectionGeometryLink::dialogApplyKeepsValuesNotEdited()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    // More decimals than the editor's spin boxes show.
    QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, "C3"), SWMM_XSECT_RECT_CLOSED, 1.234567,
                                 2.345678, 0, 0),
             SWMM_OK);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    auto *height = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"));
    auto *barrels = dlg.findChild<QSpinBox *>(QStringLiteral("xsectBarrels"));
    QVERIFY(session && height && barrels);
    QVERIFY2(!session->hasDraft(), "the rounded display counted as an edit");

    barrels->setValue(2);
    QVERIFY(applyDraft(dlg));
    Section s = section(e, "C3");
    QCOMPARE(s.barrels, 2);
    QCOMPARE(s.g[0], 1.234567);
    QCOMPARE(s.g[1], 2.345678);

    height->setValue(1.5);
    QVERIFY(applyDraft(dlg));
    s = section(e, "C3");
    QCOMPARE(s.g[0], 1.5);
    QCOMPARE(s.g[1], 2.345678);
}

void TestSectionGeometryLink::dialogAppliesATransectByName()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    const Section start = section(e, "C3");

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *transect = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectTransectPicker"));
    QVERIFY(list && transect);
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_IRREGULAR));
    transect->setCurrentText(QStringLiteral("T1"));
    QVERIFY(section(e, "C3") == start);

    QVERIFY(applyDraft(dlg));
    const int link = swmm_link_index(e, "C3");
    int shape = -1;
    double g[4]{};
    QCOMPARE(swmm_link_get_xsect(e, link, &shape, &g[0], &g[1], &g[2], &g[3]), SWMM_OK);
    QCOMPARE(shape, int(SWMM_XSECT_IRREGULAR));
    QCOMPARE(QString::fromUtf8(swmm_transect_id(e, int(std::lround(g[0])))), QStringLiteral("T1"));
    QCOMPARE(canvas.undoStack()->count(), 1);
    canvas.undoStack()->undo();
    QVERIFY(section(e, "C3") == start);
}

void TestSectionGeometryLink::layerFollowsASavedCurve()
{
    using openswmmvis::sectiongeometry::SectionGeometryRegistry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    auto *reg = qobject_cast<SectionGeometryRegistry *>(layer->ensureSectionGeometryRegistry());
    QVERIFY(reg);
    QCOMPARE(layer->ensureSectionGeometryRegistry(), reg);
    QCOMPARE(reg->providerCount(), 3);

    QSignalSpy changed(layer.get(), &SWMMModelLayer::attributeChanged);
    QSignalSpy edited(layer.get(), &SWMMModelLayer::modelEdited);
    QSignalSpy objects(layer.get(), &SWMMModelLayer::dataObjectsChanged);
    auto *pchan = reg->findByName(QStringLiteral("PCHAN"));
    QVERIFY(pchan->setVertexAt(0, -2.4, 9.6));
    QVERIFY(pchan->setVertexAt(3, 2.4, 9.6));
    QVERIFY(edited.count() >= 1);

    // C2 is drawn from PCHAN at scale 0.5: the views hear about C2, and only C2.
    QCOMPARE(reg->saveToEngine(e, QStringLiteral("PCHAN")), 1);
    QStringList names;
    for (const auto &args : changed)
        names << args.at(0).toString();
    QCOMPARE(names, QStringList{QStringLiteral("C2")});
    QVERIFY(near(fullDepth(e, swmm_link_index(e, "C2")), 4.8));
    const Section c2 = section(e, "C2");
    QVERIFY(near(openswmmvis::sectionview::linkFullDepth(e, swmm_link_index(e, "C2"), c2.shape,
                                                         c2.g[0], c2.g[1], c2.g[2], c2.g[3], true),
                 4.8));

    QVERIFY(reg->create(QStringLiteral("PNEW")));
    QVERIFY(objects.count() >= 1);
}

void TestSectionGeometryLink::editorReplacesThePreviewForAPolygon()
{
    using Column = openswmmvis::ui::SectionVertexTableModel::Column;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    {
        SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C1"));
        adapter.setModelLayer(layer.get());
        LinkCompoundEditDialog dlg(adapter.xsectionRef());
        SectionGeometryEditor *editor = geometryEditor(dlg);
        auto *preview = dlg.findChild<openswmmvis::sectionview::SectionPreviewWidget *>(
            QStringLiteral("xsectionPreview"));
        QVERIFY2(editor, "the link editor has no section geometry editor");
        QVERIFY(editor->isVisibleTo(&dlg));
        QVERIFY(!preview->isVisibleTo(&dlg));
        QAbstractItemModel *table = vertexTable(dlg);
        QVERIFY(table);
        QCOMPARE(table->rowCount(), 4);
        QCOMPARE(tableValue(table, 0, Column::X), 0.6);
        QVERIFY(near(tableValue(table, 0, Column::Bulge), std::tan(M_PI / 8)));
        auto *users = dlg.findChild<QLabel *>(QStringLiteral("xsectCurveUsers"));
        QVERIFY(users && !users->isVisibleTo(&dlg));
        // The depth scrubber fills the drawing with water.
        auto *scrubber = editor->findChild<openswmmvis::sectionview::SectionDepthScrubber *>();
        auto *drawing = editor->findChild<openswmmvis::sectionview::SectionGeometryCanvas *>();
        QVERIFY(scrubber && drawing);
        scrubber->setDepth(0.5);
        QCOMPARE(drawing->waterDepth(), 0.5);

        // The link's scale and open flag shape the draft's section, not the curve's vertices.
        dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"))->setValue(2.0);
        dlg.findChild<QCheckBox *>(QStringLiteral("xsectOpenChannel"))->setChecked(true);
        QCOMPARE(editor->provider()->scale(), 2.0);
        QVERIFY(editor->provider()->isOpen());
        QCOMPARE(tableValue(table, 0, Column::X), 0.6);
    }
    {
        SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
        adapter.setModelLayer(layer.get());
        LinkCompoundEditDialog dlg(adapter.xsectionRef());
        SectionGeometryEditor *editor = geometryEditor(dlg);
        auto *preview = dlg.findChild<openswmmvis::sectionview::SectionPreviewWidget *>(
            QStringLiteral("xsectionPreview"));
        auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
        auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"));
        QVERIFY(editor && preview && list && curve);
        // A CIRCULAR conduit opens in the editor too, without vertices to edit.
        QVERIFY(editor->isVisibleTo(&dlg));
        QVERIFY(!preview->isVisibleTo(&dlg));
        QVERIFY(!editor->provider());
        // POLYGON without a curve keeps the preview and its hint; a curve brings the editor.
        list->setCurrentRow(shapeRow(list, SWMM_XSECT_POLYGON));
        QVERIFY(!editor->isVisibleTo(&dlg));
        QVERIFY(preview->isVisibleTo(&dlg));
        curve->setCurrentText(QStringLiteral("PASYM"));
        QVERIFY(editor->isVisibleTo(&dlg));
        QVERIFY(!preview->isVisibleTo(&dlg));
        QAbstractItemModel *table = vertexTable(dlg);
        QCOMPARE(table->rowCount(), 4);
        QCOMPARE(tableValue(table, 3, Column::Y), 2.0);
    }
}

void TestSectionGeometryLink::editorTableAndDrawingShareTheSelection()
{
    using openswmmvis::sectionview::SectionGeometryCanvas;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMMLinkPropertyAdapter adapter(layer->engine(), QStringLiteral("C1"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    SectionGeometryEditor *editor = geometryEditor(dlg);
    QVERIFY(editor);
    auto *view = editor->findChild<QTableView *>(QStringLiteral("sectionVertexTable"));
    auto *drawing = editor->findChild<SectionGeometryCanvas *>();
    QVERIFY(view && drawing);
    const auto selectedRows = [view] {
        QVector<int> rows;
        for (const QModelIndex &i : view->selectionModel()->selectedRows())
            rows << i.row();
        std::sort(rows.begin(), rows.end());
        return rows;
    };

    // A row picked in the table is the vertex picked in the drawing, and the other way round.
    QCOMPARE(view->selectionBehavior(), QAbstractItemView::SelectRows);
    view->selectRow(2);
    QCOMPARE(drawing->selectedVertices(), QVector<int>{2});
    drawing->setSelectedVertices({0, 3});
    QCOMPARE(selectedRows(), (QVector<int>{0, 3}));
    QCOMPARE(view->currentIndex().row(), 3); // the last one picked

    // Another curve starts with nothing selected in either.
    dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"))
        ->setCurrentText(QStringLiteral("PCHAN"));
    QVERIFY(drawing->selectedVertices().isEmpty());
    QVERIFY(selectedRows().isEmpty());
    view->selectRow(1);
    QCOMPARE(drawing->selectedVertices(), QVector<int>{1});
}

void TestSectionGeometryLink::editorEditsAreOneApply()
{
    using Column = openswmmvis::ui::SectionVertexTableModel::Column;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    QUndoStack *undo = canvas.undoStack();
    // C3 joins C2 on PCHAN, at scale 1.
    QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, "C3"), SWMM_XSECT_POLYGON, 1.0, 1.0,
                                 swmm_table_index(e, "PCHAN"), 0.0),
             SWMM_OK);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C2"));
    adapter.setModelLayer(layer.get());

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *users = dlg.findChild<QLabel *>(QStringLiteral("xsectCurveUsers"));
    QVERIFY(users && users->isVisibleTo(&dlg));
    QVERIFY2(users->text().contains(QStringLiteral("C3")) &&
                 !users->text().contains(QStringLiteral("C2")),
             qPrintable(users->text()));
    QAbstractItemModel *table = vertexTable(dlg);
    auto *local = dlg.findChild<QUndoStack *>(QStringLiteral("xsectGeometryUndo"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(table && local && session);

    // Twice as tall: two table edits, two steps of the dialog's own Undo, nothing in the model.
    QVERIFY(table->setData(table->index(0, Column::Y), 9.6));
    QVERIFY(table->setData(table->index(3, Column::Y), 9.6));
    QCOMPARE(local->count(), 2);
    QCOMPARE(curveVertex(e, "PCHAN", 0).y(), 4.8);
    QVERIFY(near(fullDepth(e, swmm_link_index(e, "C2")), 2.4));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Unapplied);
    // The editor's Undo and Redo act on that stack, with the standard keys, inside the editor.
    SectionGeometryEditor *editor = geometryEditor(dlg);
    QVERIFY(editor);
    auto *undoAction = editor->findChild<QAction *>(QStringLiteral("sectionUndoAction"));
    auto *redoAction = editor->findChild<QAction *>(QStringLiteral("sectionRedoAction"));
    QVERIFY(undoAction && redoAction);
    QVERIFY(editor->actions().contains(undoAction) && editor->actions().contains(redoAction));
    QCOMPARE(undoAction->shortcuts(), QKeySequence::keyBindings(QKeySequence::Undo));
    QCOMPARE(redoAction->shortcuts(), QKeySequence::keyBindings(QKeySequence::Redo));
    QCOMPARE(undoAction->shortcutContext(), Qt::WidgetWithChildrenShortcut);
    undoAction->trigger();
    QCOMPARE(tableValue(table, 3, Column::Y), 4.8);
    redoAction->trigger();
    QCOMPARE(tableValue(table, 3, Column::Y), 9.6);

    // Apply: the curve, and both links drawn from it, in one step of the project's Undo.
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Applied);
    QCOMPARE(curveVertex(e, "PCHAN", 0).y(), 9.6);
    QCOMPARE(curveVertex(e, "PCHAN", 3).y(), 9.6);
    QVERIFY(near(fullDepth(e, swmm_link_index(e, "C2")), 4.8));
    QVERIFY(near(fullDepth(e, swmm_link_index(e, "C3")), 9.6));
    QCOMPARE(undo->count(), 1);
    QCOMPARE(local->count(), 0);

    undo->undo();
    QCOMPARE(curveVertex(e, "PCHAN", 0).y(), 4.8);
    QVERIFY(near(fullDepth(e, swmm_link_index(e, "C2")), 2.4));
    QVERIFY(near(fullDepth(e, swmm_link_index(e, "C3")), 4.8));
    QCOMPARE(tableValue(table, 0, Column::Y), 4.8);
    QVERIFY(!session->hasDraft());
    undo->redo();
    QCOMPARE(curveVertex(e, "PCHAN", 0).y(), 9.6);
    QCOMPARE(tableValue(table, 0, Column::Y), 9.6);
}

void TestSectionGeometryLink::editorRefusesAnInvalidBoundary()
{
    using Column = openswmmvis::ui::SectionVertexTableModel::Column;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C4"));
    adapter.setModelLayer(layer.get());

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    SectionGeometryEditor *editor = geometryEditor(dlg);
    QAbstractItemModel *table = vertexTable(dlg);
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(editor && table && session);
    // (2, 1) to (-1, 1): the edge from (2, 0) now crosses the left wall.
    QVERIFY(table->setData(table->index(2, Column::X), -1.0));
    QVERIFY(!editor->provider()->validation().ok());

    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Rejected);
    QVERIFY2(session->message().contains(QStringLiteral("PASYM")) &&
                 session->message().contains(editor->provider()->validation().message),
             qPrintable(session->message()));
    QCOMPARE(curveVertex(e, "PASYM", 2).x(), 2.0);
    QVERIFY(session->hasDraft());

    // Revert drops the vertex draft and the dialog's own Undo history.
    draftFooter(dlg)->revertButton()->click();
    QCOMPARE(tableValue(table, 2, Column::X), 2.0);
    QCOMPARE(dlg.findChild<QUndoStack *>(QStringLiteral("xsectGeometryUndo"))->count(), 0);
    QVERIFY(!session->hasDraft());
}

void TestSectionGeometryLink::editorKeepsEachCurvesDraft()
{
    using Column = openswmmvis::ui::SectionVertexTableModel::Column;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C1"));
    adapter.setModelLayer(layer.get());
    const Section start = section(e, "C1");

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"));
    auto *local = dlg.findChild<QUndoStack *>(QStringLiteral("xsectGeometryUndo"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QAbstractItemModel *table = vertexTable(dlg);
    QVERIFY(curve && local && session && table);

    QVERIFY(table->setData(table->index(1, Column::Y), 0.65));
    // Another curve: its own vertices, and the dialog's Undo starts over.
    curve->setCurrentText(QStringLiteral("PCHAN"));
    QCOMPARE(tableValue(table, 0, Column::X), -2.4);
    QCOMPARE(local->count(), 0);
    // Both curves change in the model meanwhile: the edited draft keeps its edit, the unedited
    // one follows the model.
    QVERIFY(moveCurveVertex(e, "PCIRC", 2, -0.65, 0.0));
    QVERIFY(moveCurveVertex(e, "PCHAN", 0, -2.4, 5.0));
    // Back again: the first curve's draft is still there.
    curve->setCurrentText(QStringLiteral("PCIRC"));
    QCOMPARE(tableValue(table, 1, Column::Y), 0.65);
    QCOMPARE(tableValue(table, 2, Column::X), -0.6);
    curve->setCurrentText(QStringLiteral("PCHAN"));
    QCOMPARE(tableValue(table, 0, Column::Y), 5.0);
    QVERIFY2(session->message().contains(QStringLiteral("(2 ")), qPrintable(session->message()));

    // Apply writes both: PCIRC's vertex and C1 on PCHAN; Undo takes both back.
    QVERIFY(applyDraft(dlg));
    QCOMPARE(section(e, "C1").curve, QStringLiteral("PCHAN"));
    QCOMPARE(curveVertex(e, "PCIRC", 1).y(), 0.65);
    QCOMPARE(canvas.undoStack()->count(), 1);
    canvas.undoStack()->undo();
    QVERIFY(section(e, "C1") == start);
    QCOMPARE(curveVertex(e, "PCIRC", 1).y(), 0.6);
}

void TestSectionGeometryLink::editorApplyTakesACellBeingTyped()
{
    using Column = openswmmvis::ui::SectionVertexTableModel::Column;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C2"));
    adapter.setModelLayer(layer.get());

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *view = dlg.findChild<QTableView *>(QStringLiteral("sectionVertexTable"));
    QVERIFY(view);
    QVERIFY(view->model()->setData(view->model()->index(0, Column::Y), 9.6));
    // The other wall's top is still in its cell editor when Apply is pressed.
    const QModelIndex cell = view->model()->index(3, Column::Y);
    view->setCurrentIndex(cell);
    view->edit(cell);
    QWidget *typing = nullptr;
    for (QWidget *w : view->viewport()->findChildren<QWidget *>(Qt::FindDirectChildrenOnly))
        if (w->metaObject()->userProperty().isValid())
            typing = w;
    QVERIFY2(typing, "the vertex table opened no cell editor");
    QVERIFY(typing->setProperty(typing->metaObject()->userProperty().name(), 9.6));
    QCOMPARE(tableValue(view->model(), 3, Column::Y), 4.8);

    QVERIFY(applyDraft(dlg));
    QCOMPARE(curveVertex(e, "PCHAN", 0).y(), 9.6);
    QCOMPARE(curveVertex(e, "PCHAN", 3).y(), 9.6);
}

void TestSectionGeometryLink::convertFreezesTheShapeIntoANewCurve()
{
    namespace sg = openswmmvis::sectiongeometry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    const Section start = section(e, "C3");

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    QPushButton *convert = convertButton(dlg);
    QVERIFY2(convert, "no Convert to POLYGON button");
    QVERIFY(convert->isVisibleTo(&dlg) && convert->isEnabled());
    convert->click();

    // The draft is a POLYGON on a new curve named after the link, at scale 1, closed.
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"));
    QVERIFY(curve);
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_POLYGON));
    QCOMPARE(curve->currentText(), QStringLiteral("C3_XSECT"));
    QCOMPARE(dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"))->value(), 1.0);
    QVERIFY(!dlg.findChild<QCheckBox *>(QStringLiteral("xsectOpenChannel"))->isChecked());
    QVERIFY2(!convert->isVisibleTo(&dlg), "a POLYGON has nothing to convert");

    // The editor shows it: the 2 m circle as a boundary the engine compiles, its depth exact.
    SectionGeometryEditor *editor = geometryEditor(dlg);
    QVERIFY(editor && editor->isVisibleTo(&dlg));
    sg::SectionGeometryProvider *drawn = editor->provider();
    QVERIFY(drawn);
    QVERIFY2(drawn->validation().ok(), qPrintable(drawn->validation().message));
    sg::SectionFullProperties full;
    QVERIFY(drawn->fullProperties(&full));
    QCOMPARE(full.depth, 2.0);
    QVERIFY2(std::abs(full.area / M_PI - 1.0) < 0.01, qPrintable(QString::number(full.area)));

    // The note names the source and says the outline was simplified to the engine's limit.
    QLabel *note = convertNote(dlg);
    QVERIFY(note && note->isVisibleTo(&dlg));
    const QRegularExpressionMatch m =
        QRegularExpression(QStringLiteral("^Converted from CIRCULAR\\. Simplified from (\\d+) to "
                                          "(\\d+) vertices to fit the engine's limit\\.$"))
            .match(note->text());
    QVERIFY2(m.hasMatch(), qPrintable(note->text()));
    QCOMPARE(m.captured(2).toInt(), drawn->vertexCount());
    QVERIFY(m.captured(1).toInt() > drawn->vertexCount());

    // Nothing reached the model: a draft of two changes, the new curve and the link.
    QVERIFY(section(e, "C3") == start);
    QVERIFY(sg::SectionGeometryRegistry::engineCurveIndex(e, QStringLiteral("C3_XSECT")) < 0);
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(session);
    QCOMPARE(session->state(), DataObjectDraftSession::State::Unapplied);
    QVERIFY2(session->message().contains(QStringLiteral("(2 ")), qPrintable(session->message()));

    // Back on the circle tile (now 1 m: geom1 holds the scale), the new curve is out of the draft.
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_CIRCULAR));
    QVERIFY2(session->message().contains(QStringLiteral("(1 ")), qPrintable(session->message()));
    QVERIFY(applyDraft(dlg));
    QCOMPARE(section(e, "C3").shape, int(SWMM_XSECT_CIRCULAR));
    QCOMPARE(section(e, "C3").g[0], 1.0);
    QVERIFY(sg::SectionGeometryRegistry::engineCurveIndex(e, QStringLiteral("C3_XSECT")) < 0);
}

void TestSectionGeometryLink::convertAppliesAsOneUndoStep()
{
    namespace sg = openswmmvis::sectiongeometry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    QUndoStack *undo = canvas.undoStack();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    const Section start = section(e, "C3");

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    QVERIFY(convertButton(dlg));
    convertButton(dlg)->click();
    const QVector<sg::SectionVertex> drawn = geometryEditor(dlg)->provider()->vertices();
    QVERIFY(drawn.size() >= 3);

    QVERIFY(applyDraft(dlg));
    QCOMPARE(undo->count(), 1);
    Section s = section(e, "C3");
    QCOMPARE(s.shape, int(SWMM_XSECT_POLYGON));
    QCOMPARE(s.g[0], 1.0);
    QCOMPARE(s.g[1], 0.0);
    QCOMPARE(s.curve, QStringLiteral("C3_XSECT"));
    QCOMPARE(sg::SectionGeometryRegistry::engineCurveVertices(e, QStringLiteral("C3_XSECT")),
             drawn);
    QVERIFY(near(fullDepth(e, swmm_link_index(e, "C3")), 2.0));
    auto *reg = qobject_cast<sg::SectionGeometryRegistry *>(layer->ensureSectionGeometryRegistry());
    QVERIFY(reg);
    QVERIFY2(reg->findByName(QStringLiteral("C3_XSECT")), "the layer's views never saw the curve");
    // The page shows the model again; the note stays with the curve it describes.
    QCOMPARE(dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"))->currentText(),
             QStringLiteral("C3_XSECT"));
    QVERIFY(convertNote(dlg)->isVisibleTo(&dlg));

    // Undo puts the circle back and removes the curve; Redo brings both back.
    undo->undo();
    QVERIFY(section(e, "C3") == start);
    QVERIFY(sg::SectionGeometryRegistry::engineCurveIndex(e, QStringLiteral("C3_XSECT")) < 0);
    QVERIFY(!reg->findByName(QStringLiteral("C3_XSECT")));
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_CIRCULAR));
    undo->redo();
    QCOMPARE(section(e, "C3").curve, QStringLiteral("C3_XSECT"));
    QCOMPARE(sg::SectionGeometryRegistry::engineCurveVertices(e, QStringLiteral("C3_XSECT")),
             drawn);
}

void TestSectionGeometryLink::convertNamesAroundTakenNamesAndReverts()
{
    namespace sg = openswmmvis::sectiongeometry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    // Any table holding the name takes it, a storage curve too.
    QCOMPARE(swmm_curve_add(e, "C3_XSECT", 1), SWMM_OK);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(convertButton(dlg) && curve && session);
    convertButton(dlg)->click();
    QCOMPARE(curve->currentText(), QStringLiteral("C3_XSECT_2"));

    // Revert drops the new curve with the rest of the draft.
    draftFooter(dlg)->revertButton()->click();
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_CIRCULAR));
    QCOMPARE(curve->combo()->findText(QStringLiteral("C3_XSECT_2")), -1);
    QVERIFY(!session->hasDraft());
    QVERIFY(!convertNote(dlg)->isVisibleTo(&dlg));
    QVERIFY(sg::SectionGeometryRegistry::engineCurveIndex(e, QStringLiteral("C3_XSECT_2")) < 0);

    // A second Convert replaces the first new curve, and starts from the draft as it is now.
    convertButton(dlg)->click();
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_CIRCULAR)); // geom1 is the scale, 1, now
    convertButton(dlg)->click();
    QCOMPARE(curve->currentText(), QStringLiteral("C3_XSECT_2"));
    QCOMPARE(curve->combo()->findText(QStringLiteral("C3_XSECT_3")), -1);
    QCOMPARE(editorDepth(dlg), 1.0);

    // A curve given the same name elsewhere before Apply is not taken over.
    QCOMPARE(swmm_curve_add(e, "C3_XSECT_2", 13), SWMM_OK); // an empty XPOLYGON curve
    QVERIFY(applyDraft(dlg));
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_POLYGON)); // the draft is kept
    QCOMPARE(section(e, "C3").shape, int(SWMM_XSECT_CIRCULAR));
    QVERIFY(sg::SectionGeometryRegistry::engineCurveVertices(e, QStringLiteral("C3_XSECT_2"))
                .isEmpty());
    QVERIFY2(session->message().contains(QStringLiteral("convert again")),
             qPrintable(session->message()));

    // Converting again finds a free name and drops the new curve it replaces; Apply adds it.
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_CIRCULAR));
    convertButton(dlg)->click();
    QCOMPARE(curve->currentText(), QStringLiteral("C3_XSECT_3"));
    int listed = 0;
    for (int i = 0; i < curve->combo()->count(); ++i)
        listed += curve->combo()->itemText(i) == QStringLiteral("C3_XSECT_2") ? 1 : 0;
    QCOMPARE(listed, 1); // the model's curve, not also the dropped one
    QVERIFY(applyDraft(dlg));
    QCOMPARE(section(e, "C3").curve, QStringLiteral("C3_XSECT_3"));
    QVERIFY(near(fullDepth(e, swmm_link_index(e, "C3")), 1.0));
}

void TestSectionGeometryLink::convertTakesTheDraftsTransectOrStreet()
{
    namespace sg = openswmmvis::sectiongeometry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *transect = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectTransectPicker"));
    auto *street = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectStreetPicker"));
    auto *open = dlg.findChild<QCheckBox *>(QStringLiteral("xsectOpenChannel"));
    QVERIFY(list && transect && street && open && convertButton(dlg));

    // IRREGULAR: the transect's own points, stations doubled by T2's multiplier, open.
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_IRREGULAR));
    transect->setCurrentText(QStringLiteral("T2"));
    convertButton(dlg)->click();
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_POLYGON));
    QVERIFY(open->isChecked());
    const QVector<sg::SectionVertex> vee{{0.0, 2.0, 0.0}, {2.0, 0.0, 0.0}, {4.0, 2.0, 0.0}};
    QCOMPARE(geometryEditor(dlg)->provider()->vertices(), vee);
    QCOMPARE(convertNote(dlg)->text(), QStringLiteral("Converted from IRREGULAR (T2)."));

    // STREET: the street's section outline, open, as deep as the street.
    draftFooter(dlg)->revertButton()->click();
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_STREET));
    street->setCurrentText(QStringLiteral("S1"));
    convertButton(dlg)->click();
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_POLYGON));
    QVERIFY(open->isChecked());
    QVERIFY2(convertNote(dlg)->text().startsWith(QStringLiteral("Converted from STREET (S1).")),
             qPrintable(convertNote(dlg)->text()));
    sg::SectionGeometryProvider *drawn = geometryEditor(dlg)->provider();
    QVERIFY2(drawn->validation().ok(), qPrintable(drawn->validation().message));
    sg::SectionFullProperties full;
    QVERIFY(drawn->fullProperties(&full));
    const double depth = openswmmvis::sectionview::XsectSampler::fromStreet(
                             6.0, 0.15, 2.0, 0.016, 0.0, 0.0, 2, 0.0, 0.0, 0.0, true)
                             .fullProps()
                             .yFull;
    QVERIFY(depth > 0.0);
    QVERIFY2(near(full.depth, depth),
             qPrintable(QStringLiteral("%1 vs %2").arg(full.depth).arg(depth)));
}

void TestSectionGeometryLink::convertSaysWhenTheEngineCannotDrawIt()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *transect = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectTransectPicker"));
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"));
    QPushButton *convert = convertButton(dlg);
    QVERIFY(list && transect && curve && convert);

    // Nothing to convert: no geometry (DUMMY), or no transect picked yet.
    QVERIFY(shapeRow(list, SWMM_XSECT_DUMMY) >= 0);
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_DUMMY));
    QVERIFY(!convert->isVisibleTo(&dlg));
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_IRREGULAR));
    transect->setCurrentText(QString());
    QVERIFY(convert->isVisibleTo(&dlg));
    QVERIFY(!convert->isEnabled());

    // T3's middle point is as high as its banks: its outline touches its own top edge.
    transect->setCurrentText(QStringLiteral("T3"));
    QVERIFY(convert->isEnabled());
    convert->click();
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_IRREGULAR));
    QCOMPARE(curve->combo()->findText(QStringLiteral("C3_XSECT")), -1);
    QVERIFY(convertNote(dlg)->isVisibleTo(&dlg));
    QVERIFY2(convertNote(dlg)->text().startsWith(QStringLiteral(
                 "IRREGULAR (T3) cannot become a POLYGON: its outline touches itself")),
             qPrintable(convertNote(dlg)->text()));
    // The note goes as soon as the draft changes.
    transect->setCurrentText(QStringLiteral("T1"));
    QVERIFY(!convertNote(dlg)->isVisibleTo(&dlg));
}

void TestSectionGeometryLink::convertOverlaysTheReplacedShape()
{
    using openswmmvis::ui::SectionPropertiesChartView;
    using Property = SectionPropertiesChartView::Property;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    QVERIFY(convertButton(dlg));
    convertButton(dlg)->click();
    SectionPropertiesChartView *chart = geometryEditor(dlg)->propertiesChart();
    QVERIFY(chart);
    QCOMPARE(chart->referenceKey()->name(), QStringLiteral("Original"));
    QLineSeries *area = chart->referenceSeries(Property::Area);
    QCOMPARE(area->count(), SectionPropertiesChartView::kIntervals + 1);
    // The 2 m circle against the polygon drawn inside it: as deep, and a little more area.
    const QPointF last = area->at(area->count() - 1);
    QCOMPARE(last.x(), 2.0);
    QVERIFY2(last.y() > 1.0 && last.y() < 1.01, qPrintable(QString::number(last.y())));

    // Another curve has no overlay; the converted one has it again, also after Apply.
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"));
    curve->setCurrentText(QStringLiteral("PCIRC"));
    QCOMPARE(chart->referenceSeries(Property::Area)->count(), 0);
    curve->setCurrentText(QStringLiteral("C3_XSECT"));
    QCOMPARE(chart->referenceSeries(Property::Area)->count(),
             SectionPropertiesChartView::kIntervals + 1);
    QVERIFY(applyDraft(dlg));
    QCOMPARE(chart->referenceSeries(Property::Area)->count(),
             SectionPropertiesChartView::kIntervals + 1);

    // A transect's reference is the engine's section, stations times the multiplier: T2's 2,
    // then 0 (an edit can set it; the engine reads 0 as 1). The V is as wide and as large as
    // its polygon.
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *transect = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectTransectPicker"));
    auto *transects =
        qobject_cast<openswmmvis::transect::TransectRegistry *>(layer->ensureTransectRegistry());
    openswmmvis::transect::TransectProvider *t2 =
        transects ? transects->findByName(QStringLiteral("T2")) : nullptr;
    QVERIFY(list && t2);
    for (const double multiplier : {2.0, 0.0}) {
        t2->setModifiers(multiplier, t2->elevationOffset(), t2->meanderFactor());
        list->setCurrentRow(shapeRow(list, SWMM_XSECT_IRREGULAR));
        transect->setCurrentText(QStringLiteral("T2"));
        convertButton(dlg)->click();
        for (const Property property : {Property::TopWidth, Property::Area}) {
            QLineSeries *s = chart->referenceSeries(property);
            QCOMPARE(s->count(), SectionPropertiesChartView::kIntervals + 1);
            const QPointF top = s->at(s->count() - 1);
            QCOMPARE(top.x(), 2.0);
            const QString seen = QStringLiteral("x%1: %2").arg(multiplier).arg(top.y());
            QVERIFY2(qAbs(top.y() - 1.0) < 0.02, qPrintable(seen));
        }
    }
}

void TestSectionGeometryLink::transectPreviewAppliesTheMultiplier()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMMLinkPropertyAdapter adapter(layer->engine(), QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    auto *transects =
        qobject_cast<openswmmvis::transect::TransectRegistry *>(layer->ensureTransectRegistry());
    openswmmvis::transect::TransectProvider *t2 =
        transects ? transects->findByName(QStringLiteral("T2")) : nullptr;
    QVERIFY(t2);

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *transect = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectTransectPicker"));
    auto *preview = dlg.findChild<openswmmvis::sectionview::SectionPreviewWidget *>(
        QStringLiteral("xsectionPreview"));
    QVERIFY(list && transect && preview);
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_IRREGULAR));
    // T2 is a V 2 wide at its top. The engine multiplies its stations by the station multiplier,
    // reading 0 as 1, and the preview draws the engine's section.
    for (const auto &[multiplier, width] : {std::pair{2.0, 4.0}, std::pair{0.0, 2.0}}) {
        t2->setModifiers(multiplier, t2->elevationOffset(), t2->meanderFactor());
        transect->setCurrentText(QStringLiteral("T1"));
        transect->setCurrentText(QStringLiteral("T2"));
        const DiagramPoly *drawn = conduitPoly(preview->model());
        QVERIFY(drawn);
        const QRectF box = drawn->pts.boundingRect();
        const QString seen =
            QStringLiteral("x%1: %2 x %3").arg(multiplier).arg(box.width()).arg(box.height());
        QVERIFY2(near(box.width(), width, 0.02 * width), qPrintable(seen));
        QVERIFY2(near(box.height(), 2.0, 0.02), qPrintable(seen));
    }
}

void TestSectionGeometryLink::convertScalesTheTransectsBanks()
{
    using openswmmvis::ui::SectionPropertiesChartView;
    using Property = SectionPropertiesChartView::Property;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    SWMMLinkPropertyAdapter adapter(layer->engine(), QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    auto *transects =
        qobject_cast<openswmmvis::transect::TransectRegistry *>(layer->ensureTransectRegistry());
    openswmmvis::transect::TransectProvider *t2 =
        transects ? transects->findByName(QStringLiteral("T2")) : nullptr;
    QVERIFY(t2);
    // T2 as a channel with rough overbanks (stations 0 to 4, banks on stations 1 and 3), doubled
    // by its multiplier; TW is the same channel drawn doubled, at multiplier 1 with its banks on
    // stations 2 and 6. The engine splits a section only at a bank that sits on a station, so the
    // two route alike, and their sections' hydraulic radii match, only if the banks are doubled.
    QVERIFY(t2->setAllPoints({{0.0, 2.0}, {1.0, 1.0}, {2.0, 0.0}, {3.0, 1.0}, {4.0, 2.0}}));
    t2->setModifiers(2.0, t2->elevationOffset(), t2->meanderFactor());
    t2->setBankStations(1.0, 3.0);
    t2->setRoughness(0.1, 0.1, 0.01);
    openswmmvis::transect::TransectProvider *tw = transects->create(QStringLiteral("TW"));
    QVERIFY(tw);
    QVERIFY(tw->setAllPoints({{0.0, 2.0}, {2.0, 1.0}, {4.0, 0.0}, {6.0, 1.0}, {8.0, 2.0}}));
    tw->setModifiers(1.0, 0.0, t2->meanderFactor());
    tw->setBankStations(2.0, 6.0);
    tw->setRoughness(0.1, 0.1, 0.01);

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *transect = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectTransectPicker"));
    QVERIFY(list && transect && convertButton(dlg));
    QList<QPointF> radius[2];
    for (int k : {0, 1}) {
        list->setCurrentRow(shapeRow(list, SWMM_XSECT_IRREGULAR));
        transect->setCurrentText(k ? QStringLiteral("TW") : QStringLiteral("T2"));
        convertButton(dlg)->click();
        SectionPropertiesChartView *chart = geometryEditor(dlg)->propertiesChart();
        QVERIFY(chart);
        radius[k] = chart->referenceSeries(Property::HydraulicRadius)->points();
    }
    QCOMPARE(radius[0].size(), SectionPropertiesChartView::kIntervals + 1);
    QCOMPARE(radius[1].size(), radius[0].size());
    for (int i = 0; i < radius[0].size(); ++i)
        QVERIFY2(near(radius[0][i].y(), radius[1][i].y(), 1e-9),
                 qPrintable(QStringLiteral("depth %1: %2 vs %3")
                                .arg(radius[0][i].x())
                                .arg(radius[0][i].y())
                                .arg(radius[1][i].y())));
}

void TestSectionGeometryLink::saveAndReopenKeepThePolygons()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    {
        SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C1"));
        adapter.setModelLayer(layer.get());
        LinkCompoundEditDialog dlg(adapter.xsectionRef());
        dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"))->setValue(1.25);
        QVERIFY(applyDraft(dlg));
    }
    const QString out = dataPath(QStringLiteral("link_saved_out.inp"));
    QFile::remove(out);
    QCOMPARE(swmm_model_write(e, out.toUtf8().constData()), SWMM_OK);

    auto reopened = openLayer(out);
    QVERIFY(reopened);
    SWMM_Engine r = reopened->engine();
    for (const char *link : {"C1", "C2", "C3", "C4"})
        QVERIFY2(section(r, link) == section(e, link), link);
    QCOMPARE(section(r, "C1").g[0], 1.25);
    for (const char *curve : {"PCIRC", "PCHAN", "PASYM"}) {
        const int a = swmm_table_index(e, curve), b = swmm_table_index(r, curve);
        int na = 0, nb = 0;
        swmm_table_get_point_count(e, a, &na);
        swmm_table_get_point_count(r, b, &nb);
        QCOMPARE(nb, na);
        for (int j = 0; j < na; ++j) {
            double xa = 0, ya = 0, ba = 0, xb = 0, yb = 0, bb = 0;
            swmm_curve_get_vertex(e, a, j, &xa, &ya, &ba);
            swmm_curve_get_vertex(r, b, j, &xb, &yb, &bb);
            QVERIFY2(xa == xb && ya == yb && ba == bb, curve);
        }
    }
}

void TestSectionGeometryLink::customConduitKeepsItsShape()
{
    using openswmmvis::sectionview::XsectSampler;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C5"));
    adapter.setModelLayer(layer.get());
    const Section start = section(e, "C5");
    QCOMPARE(start.shape, int(SWMM_XSECT_CUSTOM));
    QCOMPARE(start.curve, QStringLiteral("SH1"));

    // The dialog opens on the CUSTOM tile with the depth, and the shape curve picked by name.
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_CUSTOM));
    auto *depth = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"));
    auto *index = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom2"));
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectShapeCurvePicker"));
    QVERIFY(depth && index && curve);
    QCOMPARE(depth->value(), 3.0);
    QVERIFY(depth->isVisibleTo(&dlg));
    QVERIFY(!index->isVisibleTo(&dlg)); // the curve is picked by name, never typed as an index
    QVERIFY(curve->isVisibleTo(&dlg));
    QCOMPARE(curve->currentText(), QStringLiteral("SH1"));
    // SHAPE curves only: not the storage curve or the XPOLYGON curves.
    QVERIFY(curve->combo()->findText(QStringLiteral("SH1")) >= 0);
    QCOMPARE(curve->combo()->findText(QStringLiteral("FIRST")), -1);
    QCOMPARE(curve->combo()->findText(QStringLiteral("PCIRC")), -1);

    // The preview is the section the engine built for the link.
    auto *preview = dlg.findChild<openswmmvis::sectionview::SectionPreviewWidget *>(
        QStringLiteral("xsectionPreview"));
    QVERIFY(preview);
    const DiagramPoly *drawn = conduitPoly(preview->model());
    QVERIFY(drawn);
    const double wMax = XsectSampler::fromLink(e, swmm_link_index(e, "C5")).fullProps().wMax;
    QVERIFY(wMax > 0.0);
    QVERIFY2(
        near(drawn->pts.boundingRect().width(), wMax, 0.02 * wMax),
        qPrintable(QStringLiteral("%1 vs %2").arg(drawn->pts.boundingRect().width()).arg(wMax)));
    QVERIFY2(near(drawn->pts.boundingRect().height(), 3.0, 0.02),
             qPrintable(QString::number(drawn->pts.boundingRect().height())));

    // Another field applies to the CUSTOM conduit as it is.
    dlg.findChild<QSpinBox *>(QStringLiteral("xsectBarrels"))->setValue(2);
    QVERIFY(applyDraft(dlg));
    const Section s = section(e, "C5");
    QCOMPARE(s.shape, int(SWMM_XSECT_CUSTOM));
    QCOMPARE(s.g[0], 3.0);
    QCOMPARE(s.curve, QStringLiteral("SH1"));
    QCOMPARE(s.barrels, 2);
}

void TestSectionGeometryLink::customConduitFromTheGallery()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    QUndoStack *undo = canvas.undoStack();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    const Section start = section(e, "C3");

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectShapeCurvePicker"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(list && curve && session && convertButton(dlg));
    QVERIFY(shapeRow(list, SWMM_XSECT_CUSTOM) >= 0);
    QVERIFY(!curve->isVisibleTo(&dlg));

    // The CUSTOM tile needs its shape curve: Apply is refused with the reason, Convert is off.
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_CUSTOM));
    QVERIFY(curve->isVisibleTo(&dlg));
    QVERIFY(curve->currentText().isEmpty());
    QVERIFY(!convertButton(dlg)->isEnabled());
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Rejected);
    QVERIFY2(session->message().contains(QStringLiteral("shape curve")),
             qPrintable(session->message()));
    QVERIFY(section(e, "C3") == start);

    // With SH1 the 2 m depth applies as one Undo step.
    curve->setCurrentText(QStringLiteral("SH1"));
    QVERIFY(convertButton(dlg)->isEnabled());
    QVERIFY(applyDraft(dlg));
    Section s = section(e, "C3");
    QCOMPARE(s.shape, int(SWMM_XSECT_CUSTOM));
    QCOMPARE(s.g[0], 2.0);
    QCOMPARE(s.curve, QStringLiteral("SH1"));
    undo->undo();
    QVERIFY(section(e, "C3") == start);

    // Deleting FIRST moves SH1 down one index; Redo still finds it by name.
    const int before = swmm_table_index(e, "SH1");
    QCOMPARE(swmm_table_delete(e, swmm_table_index(e, "FIRST"), nullptr), SWMM_OK);
    QVERIFY(swmm_table_index(e, "SH1") != before);
    undo->redo();
    s = section(e, "C3");
    QCOMPARE(s.shape, int(SWMM_XSECT_CUSTOM));
    QCOMPARE(s.curve, QStringLiteral("SH1"));
}

void TestSectionGeometryLink::trapezoidBecomesCustom()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    // A trapezoid's side slopes are geom3 and geom4, which a CUSTOM section does not use.
    QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, "C3"), SWMM_XSECT_TRAPEZOIDAL, 2.0, 1.0, 1.0,
                                 1.0),
             SWMM_OK);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectShapeCurvePicker"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(list && curve && session);
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_TRAPEZOIDAL));
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_CUSTOM));
    curve->setCurrentText(QStringLiteral("SH1"));
    QVERIFY(applyDraft(dlg));
    QVERIFY2(session->state() == DataObjectDraftSession::State::Applied,
             qPrintable(session->message()));
    const Section s = section(e, "C3");
    QCOMPARE(s.shape, int(SWMM_XSECT_CUSTOM));
    QCOMPARE(s.g[0], 2.0);
    QCOMPARE(s.curve, QStringLiteral("SH1"));
    QCOMPARE(s.g[2], 0.0);
    QCOMPARE(s.g[3], 0.0);
}

void TestSectionGeometryLink::tableEditsKeepTheShapeCurve()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMAttributeTableModel table;
    table.setSource(layer.get(), SWMMModelLayer::CatConduits);
    QUndoStack undo;

    QString error;
    QVERIFY2(applyField(table, "C5", "link_xsect_geom1", 2.5, &undo, &error), qPrintable(error));
    QCOMPARE(section(e, "C5").g[0], 2.5);
    // Deleting a curve listed before SH1 moves it down one index; Undo still finds it by name.
    QCOMPARE(swmm_table_delete(e, swmm_table_index(e, "FIRST"), nullptr), SWMM_OK);
    undo.undo();
    const Section s = section(e, "C5");
    QCOMPARE(s.shape, int(SWMM_XSECT_CUSTOM));
    QCOMPARE(s.g[0], 3.0);
    QCOMPARE(s.curve, QStringLiteral("SH1"));
}

void TestSectionGeometryLink::convertTakesACustomShape()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C5"));
    adapter.setModelLayer(layer.get());

    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    QVERIFY(convertButton(dlg) && convertButton(dlg)->isEnabled());
    convertButton(dlg)->click();
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_POLYGON));
    QVERIFY2(convertNote(dlg)->text().startsWith(QStringLiteral("Converted from CUSTOM (SH1).")),
             qPrintable(convertNote(dlg)->text()));
    QVERIFY2(near(editorDepth(dlg), 3.0, 1e-6), qPrintable(QString::number(editorDepth(dlg))));
}

void TestSectionGeometryLink::curvePickersFollowTheModel()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMMLinkPropertyAdapter adapter(layer->engine(), QStringLiteral("C5"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *shapeCurve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectShapeCurvePicker"));
    auto *curve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(shapeCurve && curve && session);
    QCOMPARE(shapeCurve->currentText(), QStringLiteral("SH1"));

    // A SHAPE curve and an XPOLYGON curve made elsewhere join their pickers; the pick stays.
    QVERIFY(layer->createDataObject(SWMMModelLayer::DataCurves, QStringLiteral("SH2"),
                                    {{QStringLiteral("curveType"), 4}}));
    QVERIFY(layer->createDataObject(SWMMModelLayer::DataCurves, QStringLiteral("PNEW"),
                                    {{QStringLiteral("curveType"), 13}}));
    QTRY_VERIFY(shapeCurve->combo()->findText(QStringLiteral("SH2")) >= 0);
    QTRY_VERIFY(curve->combo()->findText(QStringLiteral("PNEW")) >= 0);
    QCOMPARE(shapeCurve->combo()->findText(QStringLiteral("PNEW")), -1);
    QCOMPARE(curve->combo()->findText(QStringLiteral("SH2")), -1);
    QCOMPARE(shapeCurve->currentText(), QStringLiteral("SH1"));

    // A curve removed elsewhere leaves its picker. The registry announces the removal before the
    // engine deletes the curve.
    auto *curves = qobject_cast<openswmmvis::curve::CurveRegistry *>(layer->ensureCurveRegistry());
    openswmmvis::curve::CurveProvider *sh2 =
        curves ? curves->findByName(QStringLiteral("SH2")) : nullptr;
    QVERIFY(sh2);
    curves->remove(sh2);
    QTRY_COMPARE(shapeCurve->combo()->findText(QStringLiteral("SH2")), -1);
    QCOMPARE(shapeCurve->currentText(), QStringLiteral("SH1"));
    QVERIFY(!session->hasDraft()); // following the model is not an edit

    // A picked curve removed elsewhere leaves the draft without one, and the preview says so.
    QVERIFY(layer->createDataObject(SWMMModelLayer::DataCurves, QStringLiteral("SH3"),
                                    {{QStringLiteral("curveType"), 4}}));
    QTRY_VERIFY(shapeCurve->combo()->findText(QStringLiteral("SH3")) >= 0);
    shapeCurve->setCurrentText(QStringLiteral("SH3"));
    auto *preview = dlg.findChild<openswmmvis::sectionview::SectionPreviewWidget *>(
        QStringLiteral("xsectionPreview"));
    openswmmvis::curve::CurveProvider *sh3 = curves->findByName(QStringLiteral("SH3"));
    QVERIFY(preview && sh3);
    curves->remove(sh3);
    QTRY_VERIFY(shapeCurve->currentText().isEmpty());
    QVERIFY2(preview->model().emptyText.contains(QStringLiteral("Pick a shape curve")),
             qPrintable(preview->model().emptyText));
}

void TestSectionGeometryLink::editorShowsAParametricShape()
{
    namespace sv = openswmmvis::sectionview;
    namespace sg = openswmmvis::sectiongeometry;
    using Property = openswmmvis::ui::SectionPropertiesChartView::Property;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    SectionGeometryEditor *editor = geometryEditor(dlg);
    auto *preview = dlg.findChild<sv::SectionPreviewWidget *>(QStringLiteral("xsectionPreview"));
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *geom1 = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"));
    auto *geom2 = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom2"));
    QVERIFY(editor && preview && list && geom1 && geom2);

    // C3, CIRCULAR 2.0, opens in the editor: the drawing, the scrubber and the Properties tab, and
    // no vertices to edit.
    QVERIFY(editor->isVisibleTo(&dlg));
    QVERIFY(!preview->isVisibleTo(&dlg));
    auto *tabs = editor->findChild<QTabWidget *>(QStringLiteral("sectionGeometryTabs"));
    auto *vertices = editor->findChild<QWidget *>(QStringLiteral("sectionVerticesPage"));
    QVERIFY(tabs && vertices && tabs->indexOf(vertices) >= 0);
    QVERIFY(!tabs->isTabVisible(tabs->indexOf(vertices)));
    QCOMPARE(tabs->currentWidget(), static_cast<QWidget *>(editor->propertiesChart()));
    auto *section = qobject_cast<sv::ParametricSection *>(editor->source());
    QVERIFY2(section, "the editor shows no parametric section");
    QVERIFY(!editor->provider());
    auto *drawing = editor->findChild<sv::SectionGeometryCanvas *>();
    QVERIFY(drawing);
    QCOMPARE(drawing->parametricSection(), section);

    // Its values are the engine's for the link, at every depth the chart samples.
    const sv::XsectSampler engine = sv::XsectSampler::fromLink(e, swmm_link_index(e, "C3"));
    QVERIFY(engine.isValid());
    const sv::XsectFullProps full = engine.fullProps();
    QVERIFY(near(editorDepth(dlg), 2.0));
    const QList<QPointF> area = editor->propertiesChart()->series(Property::Area)->points();
    QCOMPARE(area.size(), openswmmvis::ui::SectionPropertiesChartView::kIntervals + 1);
    for (const QPointF &pt : area) {
        double a = 0.0;
        QVERIFY(engine.propertiesAtDepth(pt.x(), &a, nullptr, nullptr));
        QVERIFY2(near(pt.y(), a / full.aFull, 1e-12), qPrintable(QString::number(pt.x())));
    }

    // The scrubber fills the drawing from the invert.
    auto *scrubber = editor->findChild<sv::SectionDepthScrubber *>();
    QVERIFY(scrubber);
    scrubber->setDepth(0.5);
    QCOMPARE(drawing->waterDepth(), 0.5);
    QVERIFY(near(drawing->waterLevel(), 0.5));

    // The geom boxes are the model: a new diameter, then a closed rectangle 1.5 high, 2.5 wide.
    geom1->setValue(3.0);
    QVERIFY(near(editorDepth(dlg), 3.0));
    QVERIFY(shapeRow(list, SWMM_XSECT_RECT_CLOSED) >= 0);
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_RECT_CLOSED));
    geom1->setValue(1.5);
    geom2->setValue(2.5);
    section = qobject_cast<sv::ParametricSection *>(editor->source());
    QVERIFY(section);
    QCOMPARE(section->shape(), int(SWMM_XSECT_RECT_CLOSED));
    sg::SectionFullProperties rect;
    QVERIFY(section->fullProperties(&rect));
    QVERIFY(near(rect.depth, 1.5) && near(rect.maxWidth, 2.5) && near(rect.area, 3.75));
    const QRectF bounds = section->outline().boundingRect();
    QVERIFY2(near(bounds.width(), 2.5) && near(bounds.height(), 1.5),
             qPrintable(QStringLiteral("%1 x %2").arg(bounds.width()).arg(bounds.height())));
    // A shape the engine tabulates has no piece budget.
    auto *meter = editor->findChild<QProgressBar *>(QStringLiteral("sectionPiecesMeter"));
    QVERIFY(meter);
    QVERIFY(!meter->isVisibleTo(&dlg));

    // A geometry the engine refuses says so, and the chart is empty.
    geom1->setValue(0.0);
    auto *message = editor->findChild<QLabel *>(QStringLiteral("sectionValidationMessage"));
    QVERIFY(message);
    QVERIFY(message->isVisibleTo(&dlg));
    QVERIFY2(message->text().contains(QStringLiteral("RECT_CLOSED")), qPrintable(message->text()));
    QVERIFY(editor->propertiesChart()->series(Property::Area)->points().isEmpty());

    // Sections drawn from a transect, a street or a shape curve keep the preview (5d-2), as does
    // DUMMY.
    for (int shape : {openswmmvis::kXsectIrregularId, openswmmvis::kXsectStreetId,
                      int(SWMM_XSECT_CUSTOM), int(SWMM_XSECT_DUMMY)}) {
        QVERIFY2(shapeRow(list, shape) >= 0, qPrintable(QString::number(shape)));
        list->setCurrentRow(shapeRow(list, shape));
        QVERIFY2(preview->isVisibleTo(&dlg), qPrintable(QString::number(shape)));
        QVERIFY(!editor->isVisibleTo(&dlg));
    }

    // A POLYGON brings back the vertices and the piece budget.
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_POLYGON));
    geom1->setValue(1.0);
    dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"))
        ->setCurrentText(QStringLiteral("PASYM"));
    QVERIFY(editor->isVisibleTo(&dlg));
    QVERIFY(editor->provider());
    QVERIFY(tabs->isTabVisible(tabs->indexOf(vertices)));
    QVERIFY(meter->isVisibleTo(&dlg));
    QVERIFY(!drawing->parametricSection());

    // Away to a parametric shape and back: a POLYGON starts without a curve, and picking the same
    // curve again brings back its draft and its steps.
    using Column = openswmmvis::ui::SectionVertexTableModel::Column;
    auto *undo = dlg.findChild<QUndoStack *>(QStringLiteral("xsectGeometryUndo"));
    QAbstractItemModel *table = vertexTable(dlg);
    QVERIFY(undo && table);
    QVERIFY(table->setData(table->index(3, int(Column::Y)), 2.5));
    QCOMPARE(undo->count(), 1);
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_RECT_CLOSED));
    QVERIFY(qobject_cast<sv::ParametricSection *>(editor->source()));
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_POLYGON));
    QVERIFY(preview->isVisibleTo(&dlg));
    dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"))
        ->setCurrentText(QStringLiteral("PASYM"));
    QVERIFY(editor->isVisibleTo(&dlg));
    QVERIFY(editor->provider());
    QCOMPARE(tableValue(vertexTable(dlg), 3, Column::Y), 2.5);
    QCOMPARE(undo->count(), 1);
}

void TestSectionGeometryLink::propertiesTabHasRoomAtTheDefaultSize()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMMLinkPropertyAdapter adapter(layer->engine(), QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    SectionGeometryEditor *editor = geometryEditor(dlg);
    auto *chart = editor->propertiesChart();
    QVERIFY(chart && chart->isVisible());
    const auto high = [editor](const char *name) {
        auto *w = editor->findChild<QWidget *>(QString::fromLatin1(name));
        return w ? w->height() : -1;
    };
    // Room for the axes, the legend and a plot about 150 px high.
    QVERIFY2(chart->height() >= 200,
             qPrintable(QStringLiteral("the chart is %1 px high in a %2 x %3 dialog (editor %4: "
                                       "drawing %5, scrubber %6, tabs %7, strip %8)")
                            .arg(chart->height())
                            .arg(dlg.width())
                            .arg(dlg.height())
                            .arg(editor->height())
                            .arg(high("sectionGeometryCanvas"))
                            .arg(high("sectionDepthScrubber"))
                            .arg(high("sectionGeometryTabs"))
                            .arg(high("sectionStatusStrip"))));
}

void TestSectionGeometryLink::editorFitsItsTextAtTheDefaultSize()
{
    // Issue #15 6e: at the dialog's default size the editor squeezes and cuts nothing it shows.
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMMLinkPropertyAdapter adapter(layer->engine(), QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    dlg.show();
    // As the app's dialog layout watcher does on show: every table column becomes Interactive
    // unless the dialog sized it itself.
    openswmmvis::ui::restoreDialogLayout(&dlg);
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    SectionGeometryEditor *editor = geometryEditor(dlg);
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *slider = editor->findChild<QSlider *>(QStringLiteral("sectionDepthSlider"));
    auto *tabs = editor->findChild<QTabWidget *>(QStringLiteral("sectionGeometryTabs"));
    auto *points = editor->findChild<QTableView *>(QStringLiteral("sectionVertexTable"));
    QVERIFY(list && slider && tabs && points);
    const QString size = QStringLiteral("in a %1 x %2 dialog").arg(dlg.width()).arg(dlg.height());

    // The depth slider keeps room to slide beside the depth and flow boxes.
    const int slide = 10 * slider->fontMetrics().averageCharWidth();
    QVERIFY2(
        slider->width() >= slide,
        qPrintable(QStringLiteral("the slider is %1 px wide %2").arg(slider->width()).arg(size)));

    // The Properties chart cuts none of its text short: legend names, axis titles, labels.
    auto *chart = editor->propertiesChart();
    QVERIFY(chart && chart->isVisible());
    QTRY_VERIFY(chart->chart()->plotArea().width() > 0);
    const QGraphicsWidget *legend = chart->chart()->legend();
    QVERIFY2(elidedChartText(chart).isEmpty(),
             qPrintable(elidedChartText(chart).join(QStringLiteral(" | ")) +
                        QStringLiteral(" (chart %1 px wide, legend %2 of the %3 px it asks) ")
                            .arg(chart->width())
                            .arg(legend->geometry().width())
                            .arg(legend->effectiveSizeHint(Qt::PreferredSize).width()) +
                        size));

    // Every column of the points table is as wide as its header, for a POLYGON's vertices and,
    // in the same view, an IRREGULAR conduit's stations.
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_POLYGON));
    dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"))
        ->setCurrentText(QStringLiteral("PASYM"));
    QVERIFY(editor->provider());
    tabs->setCurrentIndex(0);
    QTRY_VERIFY2(
        narrowColumns(points).isEmpty(),
        qPrintable(narrowColumns(points).join(QStringLiteral(", ")) + QLatin1Char(' ') + size));
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_IRREGULAR));
    dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectTransectPicker"))
        ->setCurrentText(QStringLiteral("T1"));
    QCOMPARE(tabs->tabText(0), QStringLiteral("Stations"));
    tabs->setCurrentIndex(0);
    QTRY_VERIFY2(
        narrowColumns(points).isEmpty(),
        qPrintable(narrowColumns(points).join(QStringLiteral(", ")) + QLatin1Char(' ') + size));
    // Back to the vertices: their columns come back to the view after the restore.
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_POLYGON));
    dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectCurvePicker"))
        ->setCurrentText(QStringLiteral("PASYM"));
    QCOMPARE(tabs->tabText(0), QStringLiteral("Vertices"));
    tabs->setCurrentIndex(0);
    QTRY_VERIFY2(
        narrowColumns(points).isEmpty(),
        qPrintable(narrowColumns(points).join(QStringLiteral(", ")) + QLatin1Char(' ') + size));
}

void TestSectionGeometryLink::editorHandlesDragTheGeomBoxes()
{
    namespace sv = openswmmvis::sectionview;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMMLinkPropertyAdapter adapter(layer->engine(), QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    dlg.show();
    QVERIFY(QTest::qWaitForWindowActive(&dlg));
    SectionGeometryEditor *editor = geometryEditor(dlg);
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *steps = dlg.findChild<QUndoStack *>(QStringLiteral("xsectDimensionUndo"));
    auto *curveSteps = dlg.findChild<QUndoStack *>(QStringLiteral("xsectGeometryUndo"));
    QVector<QDoubleSpinBox *> geom;
    for (int i = 1; i <= 4; ++i)
        geom << dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom%1").arg(i));
    QVERIFY(editor && list && steps && curveSteps && !geom.contains(nullptr));
    sv::SectionGeometryCanvas *drawing = editor->canvas();
    QVERIFY(drawing && drawing->parametricSection());
    const auto undoAction = [editor] {
        return editor->findChild<QAction *>(QStringLiteral("sectionUndoAction"));
    };
    const auto redoAction = [editor] {
        return editor->findChild<QAction *>(QStringLiteral("sectionRedoAction"));
    };
    QVERIFY(undoAction() && redoAction());
    const double pixel = 1.0 / drawing->pixelsPerUnit();

    // C3's crown dragged from 2 m up to 2.5 m: geom 1 follows, the drawing with it, and the drag
    // is one step of the editor's Undo.
    dragOn(drawing, drawing->mapFromModel({0.0, 2.0}), drawing->mapFromModel({0.0, 2.5}));
    const double dragged = geom[0]->value();
    QVERIFY2(std::abs(dragged - 2.5) <= pixel, qPrintable(QString::number(dragged)));
    QVERIFY(near(editorDepth(dlg), dragged));
    QCOMPARE(steps->count(), 1);
    QVERIFY(draftFooter(dlg)->applyButton()->isEnabled());
    QVERIFY(undoAction()->isEnabled());
    undoAction()->trigger();
    QCOMPARE(geom[0]->value(), 2.0);
    QVERIFY(near(editorDepth(dlg), 2.0));
    redoAction()->trigger();
    QCOMPARE(geom[0]->value(), dragged);

    // Esc during a drag puts the box back, and the release adds no step.
    const auto send = [drawing](QEvent::Type type, const QPointF &at, Qt::MouseButton button,
                                Qt::MouseButtons buttons) {
        QMouseEvent ev(type, at, drawing->mapToGlobal(at), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(drawing, &ev);
    };
    const QPointF crown = drawing->mapFromModel({0.0, dragged});
    send(QEvent::MouseButtonPress, crown, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, drawing->mapFromModel({0.0, 2.9}), Qt::NoButton, Qt::LeftButton);
    QVERIFY(geom[0]->value() > dragged);
    QTest::keyClick(drawing, Qt::Key_Escape);
    QCOMPARE(geom[0]->value(), dragged);
    send(QEvent::MouseButtonRelease, drawing->mapFromModel({0.0, 2.9}), Qt::LeftButton,
         Qt::NoButton);
    QCOMPARE(geom[0]->value(), dragged);
    QCOMPARE(steps->count(), 1);
    QVERIFY(dlg.isVisible()); // the Esc went to the drag, not the dialog

    // Held below the invert, the crown stays at the least the drag began with, however the
    // pointer moves.
    send(QEvent::MouseButtonPress, crown, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, drawing->mapFromModel({0.0, -1.0}), Qt::NoButton, Qt::LeftButton);
    const double least = geom[0]->value();
    QVERIFY2(least > 0.0 && least < 0.01, qPrintable(QString::number(least)));
    send(QEvent::MouseMove, drawing->mapFromModel({0.0, -1.5}), Qt::NoButton, Qt::LeftButton);
    QCOMPARE(geom[0]->value(), least);
    QTest::keyClick(drawing, Qt::Key_Escape);
    send(QEvent::MouseButtonRelease, drawing->mapFromModel({0.0, -1.5}), Qt::LeftButton,
         Qt::NoButton);
    QCOMPARE(geom[0]->value(), dragged);
    QCOMPARE(steps->count(), 1);

    // A step changes a box of the shape it was made on: another shape starts without steps, and
    // is fitted into the drawing however it was zoomed.
    geom[1]->setValue(2.0); // the circle has no use for boxes 2 to 4
    geom[2]->setValue(1.0);
    geom[3]->setValue(2.0);
    const QPointF middle = QRectF(drawing->rect()).center();
    QWheelEvent wheel(middle, drawing->mapToGlobal(middle), QPoint(), QPoint(0, 480), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(drawing, &wheel);
    const double zoomed = drawing->pixelsPerUnit();
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_TRAPEZOIDAL));
    QCOMPARE(steps->count(), 0);
    QVERIFY(drawing->parametricSection()->validation().ok());
    const double fitted = drawing->pixelsPerUnit();
    QVERIFY(fitted != zoomed);
    drawing->zoomToExtents();
    QCOMPARE(drawing->pixelsPerUnit(), fitted);
    geom[0]->setValue(1.0);
    drawing->zoomToExtents();
    // Its left top corner, 2.5 m out, dragged to 3 m: the left slope becomes 2.
    dragOn(drawing, drawing->mapFromModel({-2.5, 1.0}), drawing->mapFromModel({-3.0, 1.0}));
    QVERIFY2(std::abs(geom[2]->value() - 2.0) <= 2.0 / drawing->pixelsPerUnit(),
             qPrintable(QString::number(geom[2]->value())));
    QCOMPARE(geom[3]->value(), 2.0);
    QCOMPARE(steps->count(), 1);
    undoAction()->trigger();
    QCOMPARE(geom[2]->value(), 1.0);

    // A fill dragged past the crown stays where the box can hold it and the engine takes it.
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_FILLED_CIRCULAR));
    geom[0]->setValue(2.0);
    geom[1]->setValue(0.5);
    drawing->zoomToExtents();
    dragOn(drawing, drawing->mapFromModel({0.0, 0.5}), drawing->mapFromModel({0.0, 2.5}));
    QCOMPARE(geom[1]->value(), 1.9999);
    QVERIFY(drawing->parametricSection()->validation().ok());

    // The focused box accents its handle.
    geom[1]->setFocus();
    QTRY_COMPARE(drawing->accentedSlot(), 2);
    geom[0]->setFocus();
    QTRY_COMPARE(drawing->accentedSlot(), 1);
    list->setFocus();
    QTRY_COMPARE(drawing->accentedSlot(), 0);

    // Revert refills the boxes from the model and drops the steps that set them.
    QCOMPARE(steps->count(), 1);
    draftFooter(dlg)->revertButton()->click();
    QCOMPARE(geom[0]->value(), 2.0);
    QCOMPARE(steps->count(), 0);

    // None of this touched the curves' own steps.
    QCOMPARE(curveSteps->count(), 0);
}

void TestSectionGeometryLink::editorEditsTheTransect()
{
    using openswmmvis::transect::TransectProvider;
    using openswmmvis::transect::TransectRegistry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    QUndoStack *undo = canvas.undoStack();
    auto *transects = qobject_cast<TransectRegistry *>(layer->ensureTransectRegistry());
    TransectProvider *t1 = transects ? transects->findByName(QStringLiteral("T1")) : nullptr;
    QVERIFY(t1);
    const auto pickT1 = [](LinkCompoundEditDialog &dlg) {
        auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
        auto *transect = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectTransectPicker"));
        QVERIFY(list && transect);
        list->setCurrentRow(shapeRow(list, SWMM_XSECT_IRREGULAR));
        transect->setCurrentText(QStringLiteral("T1"));
    };
    // C4 is drawn from T1 as well.
    {
        SWMMLinkPropertyAdapter other(e, QStringLiteral("C4"));
        other.setModelLayer(layer.get());
        LinkCompoundEditDialog dlg(other.xsectionRef());
        pickT1(dlg);
        QVERIFY(applyDraft(dlg));
    }
    undo->clear();
    QCOMPARE(section(e, "C4").shape, int(SWMM_XSECT_IRREGULAR));

    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    dlg.show();
    QVERIFY(QTest::qWaitForWindowActive(&dlg));
    pickT1(dlg);

    // The editor shows T1's stations, with the station table in the Vertices tab's place.
    SectionGeometryEditor *editor = geometryEditor(dlg);
    auto *preview = dlg.findChild<openswmmvis::sectionview::SectionPreviewWidget *>(
        QStringLiteral("xsectionPreview"));
    QVERIFY(editor && preview);
    QVERIFY(editor->isVisibleTo(&dlg) && !preview->isVisibleTo(&dlg));
    QVERIFY(qobject_cast<openswmmvis::sectionview::TransectPoints *>(editor->source()));
    auto *tabs = editor->findChild<QTabWidget *>(QStringLiteral("sectionGeometryTabs"));
    QVERIFY(tabs && tabs->isTabVisible(0));
    QCOMPARE(tabs->tabText(0), QStringLiteral("Stations"));
    QAbstractItemModel *table = vertexTable(dlg);
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 4);
    QCOMPARE(table->columnCount(), 2);
    QVERIFY(near(editorDepth(dlg), 3.0));
    // Every other conduit drawn from T1 changes with it on Apply.
    auto *users = dlg.findChild<QLabel *>(QStringLiteral("xsectCurveUsers"));
    QVERIFY(users && users->isVisibleTo(&dlg));
    QVERIFY2(users->text().contains(QStringLiteral("C4")) &&
                 !users->text().contains(QStringLiteral("C3")),
             qPrintable(users->text()));
    auto *local = dlg.findChild<QUndoStack *>(QStringLiteral("xsectTransectUndo"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(local && session);
    // The depth scrubber, the chart and the status strip show T1's draft too, and the drawing and
    // the table share one selection.
    auto *scrubber = editor->findChild<openswmmvis::sectionview::SectionDepthScrubber *>(
        QStringLiteral("sectionDepthScrubber"));
    auto *strip = editor->findChild<openswmmvis::sectionview::SectionStatusStrip *>(
        QStringLiteral("sectionStatusStrip"));
    QVERIFY(scrubber && strip);
    QVERIFY(scrubber->provider() == editor->source() && strip->provider() == editor->source() &&
            editor->propertiesChart()->provider() == editor->source());
    auto *view = dlg.findChild<QTableView *>(QStringLiteral("sectionVertexTable"));
    QVERIFY(view);
    view->selectRow(2);
    QCOMPARE(editor->canvas()->selectedVertices(), QVector<int>{2});
    view->clearSelection();

    // A meter deeper: the bed's two stations lowered in the table, two steps of the dialog's own
    // Undo, nothing in the model.
    QVERIFY(table->setData(table->index(1, 1), -1.0));
    QVERIFY(table->setData(table->index(2, 1), -1.0));
    QCOMPARE(local->count(), 2);
    QVERIFY(near(editorDepth(dlg), 4.0));
    QCOMPARE(t1->pointAt(1).elevation, 0.0);
    QCOMPARE(engineStationElevation(e, "T1", 1), 0.0);
    QCOMPARE(session->state(), DataObjectDraftSession::State::Unapplied);

    // A station dragged on the drawing is a third step; the editor's Undo takes it back.
    openswmmvis::sectionview::SectionGeometryCanvas *drawing = editor->canvas();
    drawing->setSnapToGrid(false);
    drawing->zoomToExtents();
    const double pixel = 1.0 / drawing->pixelsPerUnit();
    dragOn(drawing, drawing->mapFromModel({8.0, -1.0}), drawing->mapFromModel({7.0, -1.0}));
    QCOMPARE(local->count(), 3);
    QVERIFY2(std::abs(tableValue(table, 2, 0) - 7.0) <= 2.0 * pixel,
             qPrintable(QString::number(tableValue(table, 2, 0))));
    auto *undoAction = editor->findChild<QAction *>(QStringLiteral("sectionUndoAction"));
    QVERIFY(undoAction);
    undoAction->trigger();
    QCOMPARE(tableValue(table, 2, 0), 8.0);

    // Apply: T1 (in the transects and the engine; the conduits drawn from it read it when the
    // model is opened to run) and C3 drawn from it, in one step of the project's Undo.
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Applied);
    QCOMPARE(t1->pointAt(1).elevation, -1.0);
    QCOMPARE(t1->pointAt(2).elevation, -1.0);
    QCOMPARE(engineStationElevation(e, "T1", 1), -1.0);
    QCOMPARE(engineStationElevation(e, "T1", 2), -1.0);
    QCOMPARE(section(e, "C3").shape, int(SWMM_XSECT_IRREGULAR));
    QCOMPARE(undo->count(), 1);
    QCOMPARE(local->count(), 0);
    // The dialog shows what the model kept: C3 drawn from T1, which lists C4 alone. An edit of the
    // transect alone is a draft too.
    QVERIFY2(users->text().contains(QStringLiteral("C4")) &&
                 !users->text().contains(QStringLiteral("C3")),
             qPrintable(users->text()));
    table = vertexTable(dlg);
    QVERIFY(table->setData(table->index(1, 1), -2.0));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Unapplied);
    draftFooter(dlg)->revertButton()->click();
    QCOMPARE(tableValue(vertexTable(dlg), 1, 1), -1.0);
    undo->undo();
    QCOMPARE(t1->pointAt(1).elevation, 0.0);
    QCOMPARE(engineStationElevation(e, "T1", 1), 0.0);
    QCOMPARE(section(e, "C3").shape, int(SWMM_XSECT_CIRCULAR));
}

void TestSectionGeometryLink::transectDraftsFollowTheModelUntilEdited()
{
    using openswmmvis::transect::TransectProvider;
    using openswmmvis::transect::TransectRegistry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    auto *transects = qobject_cast<TransectRegistry *>(layer->ensureTransectRegistry());
    TransectProvider *t1 = transects ? transects->findByName(QStringLiteral("T1")) : nullptr;
    QVERIFY(t1);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *transect = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectTransectPicker"));
    auto *local = dlg.findChild<QUndoStack *>(QStringLiteral("xsectTransectUndo"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(list && transect && local && session);
    const auto pick = [&](const char *name) {
        list->setCurrentRow(shapeRow(list, SWMM_XSECT_IRREGULAR));
        transect->setCurrentText(QString::fromLatin1(name));
    };
    pick("T1");
    QAbstractItemModel *table = vertexTable(dlg);
    QVERIFY(table);
    // Picking a transect is no edit of it, and no other conduit is drawn from T1.
    auto *users = dlg.findChild<QLabel *>(QStringLiteral("xsectCurveUsers"));
    QVERIFY(users && !users->isVisibleTo(&dlg));
    QCOMPARE(local->count(), 0);

    // Not edited, T1's draft follows a change made elsewhere (the Transect Editor).
    QVERIFY(t1->setElevationAt(1, -0.25));
    pick("T2");
    pick("T1");
    QCOMPARE(tableValue(vertexTable(dlg), 1, 1), -0.25);

    // Edited, it is kept until Apply or Revert; another transect's steps are a new Undo.
    table = vertexTable(dlg);
    QVERIFY(table->setData(table->index(2, 1), -0.5));
    QCOMPARE(local->count(), 1);
    pick("T2");
    QCOMPARE(local->count(), 0);
    QCOMPARE(vertexTable(dlg)->rowCount(), 3);
    QVERIFY(t1->setElevationAt(1, -0.75));
    pick("T1");
    QCOMPARE(tableValue(vertexTable(dlg), 1, 1), -0.25);
    QCOMPARE(tableValue(vertexTable(dlg), 2, 1), -0.5);

    // Convert to POLYGON takes the transect as drawn: 3.5 deep, not the model's 3.75.
    QVERIFY(convertButton(dlg) && convertButton(dlg)->isEnabled());
    convertButton(dlg)->click();
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_POLYGON));
    QVERIFY2(near(editorDepth(dlg), 3.5, 1e-6), qPrintable(QString::number(editorDepth(dlg))));
    // The editor shows the new curve, with its vertex table.
    SectionGeometryEditor *editor = geometryEditor(dlg);
    QVERIFY(
        qobject_cast<openswmmvis::sectiongeometry::SectionGeometryProvider *>(editor->source()));
    QCOMPARE(editor->findChild<QTabWidget *>(QStringLiteral("sectionGeometryTabs"))->tabText(0),
             QStringLiteral("Vertices"));
    QVERIFY(qobject_cast<openswmmvis::ui::SectionVertexTableModel *>(vertexTable(dlg)));

    // Revert drops the draft: T1 is the model's again.
    draftFooter(dlg)->revertButton()->click();
    pick("T1");
    QCOMPARE(tableValue(vertexTable(dlg), 1, 1), -0.75);
    QCOMPARE(tableValue(vertexTable(dlg), 2, 1), 0.0);

    // A transect the engine builds no section from (flat) is refused by Apply, nothing written.
    table = vertexTable(dlg);
    QVERIFY(table->setData(table->index(1, 1), 3.0));
    QVERIFY(table->setData(table->index(2, 1), 3.0));
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Rejected);
    QCOMPARE(t1->pointAt(2).elevation, 0.0);
    QCOMPARE(section(e, "C3").shape, int(SWMM_XSECT_CIRCULAR));
}

void TestSectionGeometryLink::editorDragsTheTransectsBanks()
{
    using openswmmvis::transect::TransectProvider;
    using openswmmvis::transect::TransectRegistry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    auto *transects = qobject_cast<TransectRegistry *>(layer->ensureTransectRegistry());
    TransectProvider *t1 = transects ? transects->findByName(QStringLiteral("T1")) : nullptr;
    QVERIFY(t1);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C3"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    dlg.show();
    QVERIFY(QTest::qWaitForWindowActive(&dlg));
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    auto *transect = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectTransectPicker"));
    auto *local = dlg.findChild<QUndoStack *>(QStringLiteral("xsectTransectUndo"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(list && transect && local && session);
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_IRREGULAR));
    transect->setCurrentText(QStringLiteral("T1"));
    QVERIFY(applyDraft(dlg));
    QCOMPARE(local->count(), 0);

    // T1's banks meet at its first station. Dragged right, from well below that station, the right
    // bank lands on station 8: a step of the dialog's own Undo, nothing in the model.
    QCOMPARE(t1->xLeftBank(), 0.0);
    QCOMPARE(t1->xRightBank(), 0.0);
    openswmmvis::sectionview::SectionGeometryCanvas *drawing = geometryEditor(dlg)->canvas();
    drawing->zoomToExtents();
    dragOn(drawing, drawing->mapFromModel({0.0, 1.5}), drawing->mapFromModel({7.6, 1.5}));
    QCOMPARE(local->count(), 1);
    QCOMPARE(session->state(), DataObjectDraftSession::State::Unapplied);
    QCOMPARE(t1->xRightBank(), 0.0);
    QCOMPARE(engineBanks(e, "T1"), std::make_pair(0.0, 0.0));

    // Apply writes the banks to T1 and the engine.
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Applied);
    QCOMPARE(t1->xLeftBank(), 0.0);
    QCOMPARE(t1->xRightBank(), 8.0);
    QCOMPARE(engineBanks(e, "T1"), std::make_pair(0.0, 8.0));
}

void TestSectionGeometryLink::curvesEditorRebuildsCustomConduits()
{
    using openswmmvis::curve::CurvePoint;
    using openswmmvis::curve::CurveProvider;
    using openswmmvis::curve::CurveRegistry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    auto *curves = qobject_cast<CurveRegistry *>(layer->ensureCurveRegistry());
    CurveProvider *sh1 = curves ? curves->findByName(QStringLiteral("SH1")) : nullptr;
    QVERIFY(sh1);
    // C3 is drawn from SH1 as well, 2 deep.
    QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, "C3"), SWMM_XSECT_CUSTOM, 2.0,
                                 swmm_table_index(e, "SH1"), 0.0, 0.0),
             SWMM_OK);
    // C4 is drawn from another shape curve, SH9, 1 deep.
    CurveProvider *sh9 =
        curves->create(QStringLiteral("SH9"), openswmmvis::curve::CurveType::Shape);
    QVERIFY(sh9 && sh9->setAllPoints({CurvePoint{0.0, 0.5}, CurvePoint{1.0, 0.5}}));
    QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, "C4"), SWMM_XSECT_CUSTOM, 1.0,
                                 swmm_table_index(e, "SH9"), 0.0, 0.0),
             SWMM_OK);
    const double c3Area = fullArea(e, "C3");
    const double c5Area = fullArea(e, "C5");
    const double c1Area = fullArea(e, "C1");
    const double c4Area = fullArea(e, "C4");
    QVERIFY(c3Area > 0.0 && c5Area > 0.0 && c4Area > 0.0);
    QSignalSpy changed(layer.get(), &SWMMModelLayer::attributeChanged);
    const auto announced = [&changed] {
        QStringList ids;
        for (const QList<QVariant> &args : std::as_const(changed))
            ids << args.at(0).toString();
        changed.clear();
        return ids;
    };

    // SH1 twice as wide at every depth, as the Curves editor writes it: both conduits drawn from
    // it are built again from the new curve and announced; the rest are left alone.
    QVector<CurvePoint> wider = sh1->points();
    for (CurvePoint &p : wider)
        p.y *= 2.0;
    QVERIFY(sh1->setAllPoints(wider));
    QVERIFY2(std::abs(fullArea(e, "C3") - 2.0 * c3Area) <= 1e-9 * c3Area,
             qPrintable(QString::number(fullArea(e, "C3"))));
    QVERIFY2(std::abs(fullArea(e, "C5") - 2.0 * c5Area) <= 1e-9 * c5Area,
             qPrintable(QString::number(fullArea(e, "C5"))));
    QCOMPARE(fullArea(e, "C1"), c1Area);
    QCOMPARE(fullArea(e, "C4"), c4Area);
    QStringList ids = announced();
    ids.sort();
    QCOMPARE(ids, (QStringList{QStringLiteral("C3"), QStringLiteral("C5")}));

    // One point moved: built again from it too.
    QVERIFY(sh1->setYAt(1, 2.0 * wider[1].y));
    QVERIFY(fullArea(e, "C5") > 2.0 * c5Area);
    QVERIFY(announced().contains(QStringLiteral("C5")));

    // A curve no conduit can be drawn from (one point): the conduits keep the section they had,
    // and none is announced.
    const double kept = fullArea(e, "C5");
    QVERIFY(sh1->setAllPoints({CurvePoint{0.0, 1.0}}));
    QCOMPARE(fullArea(e, "C5"), kept);
    QVERIFY(announced().isEmpty());
}

void TestSectionGeometryLink::editorEditsTheShapeCurve()
{
    using openswmmvis::curve::CurveProvider;
    using openswmmvis::curve::CurveRegistry;
    using openswmmvis::sectionview::XsectSampler;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    QUndoStack *undo = canvas.undoStack();
    auto *curves = qobject_cast<CurveRegistry *>(layer->ensureCurveRegistry());
    CurveProvider *sh1 = curves ? curves->findByName(QStringLiteral("SH1")) : nullptr;
    QVERIFY(sh1);
    // C3 is drawn from SH1 as well, 2 deep.
    QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, "C3"), SWMM_XSECT_CUSTOM, 2.0,
                                 swmm_table_index(e, "SH1"), 0.0, 0.0),
             SWMM_OK);
    const double c3Area = fullArea(e, "C3");
    const double c5Area = fullArea(e, "C5");
    QVERIFY(c3Area > 0.0 && c5Area > 0.0);

    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C5"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    dlg.show();
    QVERIFY(QTest::qWaitForWindowActive(&dlg));

    // The editor shows SH1 at C5's depth, with the curve's point table in the Vertices tab's place.
    SectionGeometryEditor *editor = geometryEditor(dlg);
    auto *preview = dlg.findChild<openswmmvis::sectionview::SectionPreviewWidget *>(
        QStringLiteral("xsectionPreview"));
    QVERIFY(editor && preview);
    QVERIFY(editor->isVisibleTo(&dlg) && !preview->isVisibleTo(&dlg));
    QVERIFY(qobject_cast<openswmmvis::sectionview::ShapePoints *>(editor->source()));
    auto *tabs = editor->findChild<QTabWidget *>(QStringLiteral("sectionGeometryTabs"));
    QVERIFY(tabs && tabs->isTabVisible(0));
    QCOMPARE(tabs->tabText(0), QStringLiteral("Shape"));
    QAbstractItemModel *table = vertexTable(dlg);
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 3);
    QCOMPARE(table->columnCount(), 2);
    QVERIFY(near(editorDepth(dlg), 3.0));
    // The conduit's depth draws the curve.
    auto *depth = dlg.findChild<QDoubleSpinBox *>(QStringLiteral("xsectGeom1"));
    QVERIFY(depth);
    depth->setValue(4.0);
    QVERIFY(near(editorDepth(dlg), 4.0));
    depth->setValue(3.0);
    QVERIFY(near(editorDepth(dlg), 3.0));
    // Every other CUSTOM conduit drawn from SH1 changes with it on Apply.
    auto *users = dlg.findChild<QLabel *>(QStringLiteral("xsectCurveUsers"));
    QVERIFY(users && users->isVisibleTo(&dlg));
    QVERIFY2(users->text().contains(QStringLiteral("C3")) &&
                 !users->text().contains(QStringLiteral("C5")),
             qPrintable(users->text()));
    auto *local = dlg.findChild<QUndoStack *>(QStringLiteral("xsectShapeCurveUndo"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(local && session);
    QVERIFY(!session->hasDraft());

    // Point 1 narrower in the table: a step of the dialog's own Undo, nothing in the model.
    QVERIFY(table->setData(table->index(1, 1), 0.8));
    QCOMPARE(local->count(), 1);
    QCOMPARE(sh1->pointAt(1).y, 1.0);
    QCOMPARE(tablePoint(e, "SH1", 1).y(), 1.0);
    QCOMPARE(session->state(), DataObjectDraftSession::State::Unapplied);

    // The crown point dragged wider on the drawing is a second step; the editor's Undo gives its
    // width back exactly.
    openswmmvis::sectionview::SectionGeometryCanvas *drawing = editor->canvas();
    drawing->setSnapToGrid(false);
    drawing->zoomToExtents();
    dragOn(drawing, drawing->mapFromModel({0.3, 1.0}), drawing->mapFromModel({0.4, 1.0}));
    QCOMPARE(local->count(), 2);
    QVERIFY2(tableValue(table, 2, 1) > 0.7, qPrintable(QString::number(tableValue(table, 2, 1))));
    auto *undoAction = editor->findChild<QAction *>(QStringLiteral("sectionUndoAction"));
    QVERIFY(undoAction);
    undoAction->trigger();
    QVERIFY(tableValue(table, 2, 1) == 0.6);

    // Apply: SH1 (in the curves and the engine) and the sections the engine builds from it, C5's
    // and C3's, in one step of the project's Undo.
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Applied);
    QCOMPARE(sh1->pointAt(1).y, 0.8);
    QCOMPARE(tablePoint(e, "SH1", 1).y(), 0.8);
    const QVector<double> depths{0.0, 0.5, 1.0};
    const double ratio =
        XsectSampler::fromCurve(3.0, depths, {0.4, 0.8, 0.6}, false).fullProps().aFull /
        XsectSampler::fromCurve(3.0, depths, {0.4, 1.0, 0.6}, false).fullProps().aFull;
    QVERIFY(ratio > 0.0 && ratio < 0.95);
    QVERIFY2(near(fullArea(e, "C5"), ratio * c5Area, 1e-9 * c5Area),
             qPrintable(QStringLiteral("%1 vs %2").arg(fullArea(e, "C5")).arg(ratio * c5Area)));
    QVERIFY2(near(fullArea(e, "C3"), ratio * c3Area, 1e-9 * c3Area),
             qPrintable(QStringLiteral("%1 vs %2").arg(fullArea(e, "C3")).arg(ratio * c3Area)));
    QCOMPARE(section(e, "C5").curve, QStringLiteral("SH1"));
    QCOMPARE(section(e, "C3").g[0], 2.0);
    QCOMPARE(undo->count(), 1);
    QCOMPARE(local->count(), 0);

    // Undo puts SH1 and the sections back, and the dialog shows them.
    undo->undo();
    QCOMPARE(sh1->pointAt(1).y, 1.0);
    QCOMPARE(tablePoint(e, "SH1", 1).y(), 1.0);
    QVERIFY(near(fullArea(e, "C5"), c5Area, 1e-9 * c5Area));
    QVERIFY(near(fullArea(e, "C3"), c3Area, 1e-9 * c3Area));
    QCOMPARE(tableValue(vertexTable(dlg), 1, 1), 1.0);
}

void TestSectionGeometryLink::shapeCurveDraftsFollowTheModelUntilEdited()
{
    using openswmmvis::curve::CurveProvider;
    using openswmmvis::curve::CurveRegistry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    auto *curves = qobject_cast<CurveRegistry *>(layer->ensureCurveRegistry());
    CurveProvider *sh1 = curves ? curves->findByName(QStringLiteral("SH1")) : nullptr;
    QVERIFY(sh1);
    QVERIFY(layer->createDataObject(SWMMModelLayer::DataCurves, QStringLiteral("SH2"),
                                    {{QStringLiteral("curveType"), 4}}));
    CurveProvider *sh2 = curves->findByName(QStringLiteral("SH2"));
    QVERIFY(sh2 && sh2->setAllPoints({{0.0, 1.0}, {1.0, 1.0}}));
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C5"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    auto *shapeCurve = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectShapeCurvePicker"));
    auto *local = dlg.findChild<QUndoStack *>(QStringLiteral("xsectShapeCurveUndo"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(shapeCurve && local && session);
    QTRY_VERIFY(shapeCurve->combo()->findText(QStringLiteral("SH2")) >= 0);
    const auto pick = [&](const char *name) {
        shapeCurve->setCurrentText(QString::fromLatin1(name));
    };
    // Picking a curve is no edit of it, and no other conduit is drawn from SH1.
    QAbstractItemModel *table = vertexTable(dlg);
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 3);
    auto *users = dlg.findChild<QLabel *>(QStringLiteral("xsectCurveUsers"));
    QVERIFY(users && !users->isVisibleTo(&dlg));
    QCOMPARE(local->count(), 0);

    // Not edited, SH1's draft follows a change made elsewhere (the Curves editor).
    QVERIFY(sh1->setYAt(1, 0.9));
    pick("SH2");
    pick("SH1");
    QCOMPARE(tableValue(vertexTable(dlg), 1, 1), 0.9);
    QVERIFY(!session->hasDraft()); // following the model is not an edit

    // Edited, it is kept until Apply or Revert; another curve's steps are a new Undo.
    table = vertexTable(dlg);
    QVERIFY(table->setData(table->index(2, 1), 0.1));
    QCOMPARE(local->count(), 1);
    pick("SH2");
    QCOMPARE(local->count(), 0);
    QCOMPARE(vertexTable(dlg)->rowCount(), 2);
    QVERIFY(sh1->setYAt(1, 0.5));
    pick("SH1");
    QCOMPARE(tableValue(vertexTable(dlg), 1, 1), 0.9);
    QCOMPARE(tableValue(vertexTable(dlg), 2, 1), 0.1);

    // Convert to POLYGON takes the curve as drawn: 2.7 wide (0.9 of 3), not the model's 1.8.
    QVERIFY(convertButton(dlg) && convertButton(dlg)->isEnabled());
    convertButton(dlg)->click();
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_POLYGON));
    openswmmvis::sectiongeometry::SectionFullProperties full;
    QVERIFY(geometryEditor(dlg)->source()->fullProperties(&full));
    QVERIFY2(near(full.maxWidth, 2.7, 0.01), qPrintable(QString::number(full.maxWidth)));

    // Revert drops the draft: SH1 is the model's again.
    draftFooter(dlg)->revertButton()->click();
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_CUSTOM));
    QCOMPARE(tableValue(vertexTable(dlg), 1, 1), 0.5);
    QCOMPARE(tableValue(vertexTable(dlg), 2, 1), 0.6);

    // A curve the engine builds no section from (a negative width) is refused by Apply, nothing
    // written.
    table = vertexTable(dlg);
    QVERIFY(table->setData(table->index(0, 1), -0.5));
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Rejected);
    QVERIFY2(session->message().contains(QStringLiteral("SH1")), qPrintable(session->message()));
    QCOMPARE(sh1->pointAt(0).y, 0.4);
    QCOMPARE(tablePoint(e, "SH1", 0).y(), 0.4);

    // An edited curve removed elsewhere is refused by Apply, with its name.
    draftFooter(dlg)->revertButton()->click();
    pick("SH2");
    table = vertexTable(dlg);
    QVERIFY(table->setData(table->index(1, 1), 0.5));
    pick("SH1");
    curves->remove(sh2);
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Rejected);
    QVERIFY2(session->message().contains(QStringLiteral("SH2")) &&
                 session->message().contains(QStringLiteral("removed")),
             qPrintable(session->message()));
}

void TestSectionGeometryLink::editorEditsTheStreet()
{
    using openswmmvis::sectionview::StreetSection;
    using openswmmvis::street::StreetProvider;
    using openswmmvis::street::StreetRegistry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    QUndoStack *undo = canvas.undoStack();
    auto *streets = qobject_cast<StreetRegistry *>(layer->ensureStreetRegistry());
    StreetProvider *s1 = streets ? streets->findByName(QStringLiteral("S1")) : nullptr;
    QVERIFY(s1);
    // C3 and C4 are drawn from S1 (a curb 0.15 high, a road 6 wide to the crown).
    const int s1Index = swmm_street_index(e, "S1");
    for (const char *link : {"C3", "C4"})
        QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, link), SWMM_XSECT_STREET, s1Index, 0.0,
                                     0.0, 0.0),
                 SWMM_OK);
    const double area = fullArea(e, "C4");
    QVERIFY(area > 0.0);
    QCOMPARE(fullArea(e, "C3"), area);
    // C5 is drawn from another street, S2.
    StreetProvider *s2 = streets->create(QStringLiteral("S2"));
    QVERIFY(s2);
    s2->setCrownWidth(10.0);
    QCOMPARE(streets->saveToEngine(e, QStringLiteral("S2")), 1);
    QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, "C5"), SWMM_XSECT_STREET,
                                 swmm_street_index(e, "S2"), 0.0, 0.0, 0.0),
             SWMM_OK);

    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C4"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    dlg.show();
    QVERIFY(QTest::qWaitForWindowActive(&dlg));

    // The editor shows S1 as the engine builds it, without a point table: a street has no points.
    SectionGeometryEditor *editor = geometryEditor(dlg);
    QVERIFY(editor && editor->isVisibleTo(&dlg));
    auto *street = qobject_cast<StreetSection *>(editor->source());
    QVERIFY(street);
    QVERIFY(street->street() != s1); // a draft copy
    QVERIFY(street->street()->params() == s1->params());
    auto *tabs = editor->findChild<QTabWidget *>(QStringLiteral("sectionGeometryTabs"));
    QVERIFY(tabs && !tabs->isTabVisible(0) && tabs->currentIndex() != 0);
    // Every other STREET conduit drawn from S1 changes with it on Apply.
    auto *users = dlg.findChild<QLabel *>(QStringLiteral("xsectCurveUsers"));
    QVERIFY(users && users->isVisibleTo(&dlg));
    QVERIFY2(users->text().contains(QStringLiteral("C3")) &&
                 !users->text().contains(QStringLiteral("C4")) &&
                 !users->text().contains(QStringLiteral("C5")),
             qPrintable(users->text()));
    auto *local = dlg.findChild<QUndoStack *>(QStringLiteral("xsectStreetUndo"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(local && session);
    QVERIFY(!session->hasDraft());

    // The curb dragged from 0.15 to 0.25 high (the backing width's handle shares the curb's top; a
    // move up takes the curb): a step of the dialog's own Undo, nothing in the model.
    openswmmvis::sectionview::SectionGeometryCanvas *drawing = editor->canvas();
    drawing->setSnapToGrid(false);
    drawing->zoomToExtents();
    const auto dragCurb = [&](double from, double to) {
        dragOn(drawing, drawing->mapFromModel({0.0, from}), drawing->mapFromModel({0.0, to}));
    };
    dragCurb(0.15, 0.25);
    QCOMPARE(local->count(), 1);
    QVERIFY2(near(street->street()->curbHeight(), 0.25),
             qPrintable(QString::number(street->street()->curbHeight())));
    QCOMPARE(s1->curbHeight(), 0.15);
    QCOMPARE(engineCurbHeight(e, "S1"), 0.15);
    QCOMPARE(session->state(), DataObjectDraftSession::State::Unapplied);
    // The editor's Undo gives it back exactly; the drag again stays.
    auto *undoAction = editor->findChild<QAction *>(QStringLiteral("sectionUndoAction"));
    QVERIFY(undoAction);
    undoAction->trigger();
    QVERIFY(street->street()->curbHeight() == 0.15);
    dragCurb(0.15, 0.25);

    // Apply: S1 (in the streets and the engine) and the sections the engine builds from it, C4's
    // and C3's, in one step of the project's Undo, announced.
    QSignalSpy announced(layer.get(), &SWMMModelLayer::attributeChanged);
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Applied);
    QVERIFY(near(s1->curbHeight(), 0.25));
    QVERIFY(near(engineCurbHeight(e, "S1"), 0.25));
    QStringList named;
    for (const QList<QVariant> &args : std::as_const(announced))
        named << args.at(0).toString();
    QVERIFY2(named.contains(QStringLiteral("C3")) && !named.contains(QStringLiteral("C5")),
             qPrintable(named.join(u' ')));
    QCOMPARE(undo->count(), 1);
    QCOMPARE(local->count(), 0);
    // As a conduit set on S1 now is built: C2, the reference.
    QCOMPARE(
        swmm_link_set_xsect(e, swmm_link_index(e, "C2"), SWMM_XSECT_STREET, s1Index, 0.0, 0.0, 0.0),
        SWMM_OK);
    const double rebuilt = fullArea(e, "C2");
    QVERIFY2(rebuilt > 1.2 * area, qPrintable(QStringLiteral("%1 vs %2").arg(rebuilt).arg(area)));
    QVERIFY(near(fullArea(e, "C4"), rebuilt, 1e-12 * rebuilt));
    QVERIFY(near(fullArea(e, "C3"), rebuilt, 1e-12 * rebuilt));

    // Undo puts S1 and the sections back, and the dialog shows them.
    undo->undo();
    QCOMPARE(s1->curbHeight(), 0.15);
    QCOMPARE(engineCurbHeight(e, "S1"), 0.15);
    QVERIFY(near(fullArea(e, "C4"), area, 1e-12 * area));
    QVERIFY(near(fullArea(e, "C3"), area, 1e-12 * area));
    auto *shown = qobject_cast<StreetSection *>(geometryEditor(dlg)->source());
    QVERIFY(shown && shown->street()->curbHeight() == 0.15);

    // A conduit edit with S1 shown but not edited leaves S1 and C3 alone.
    auto *barrels = dlg.findChild<QSpinBox *>(QStringLiteral("xsectBarrels"));
    QVERIFY(barrels);
    barrels->setValue(2);
    announced.clear();
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Applied);
    named.clear();
    for (const QList<QVariant> &args : std::as_const(announced))
        named << args.at(0).toString();
    QVERIFY2(named.contains(QStringLiteral("C4")) && !named.contains(QStringLiteral("C3")),
             qPrintable(named.join(u' ')));
}

void TestSectionGeometryLink::streetDraftsFollowTheModelUntilEdited()
{
    using openswmmvis::sectionview::StreetSection;
    using openswmmvis::street::StreetProvider;
    using openswmmvis::street::StreetRegistry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    auto *streets = qobject_cast<StreetRegistry *>(layer->ensureStreetRegistry());
    StreetProvider *s1 = streets ? streets->findByName(QStringLiteral("S1")) : nullptr;
    QVERIFY(s1);
    StreetProvider *s2 = streets->create(QStringLiteral("S2"));
    QVERIFY(s2);
    s2->setCrownWidth(10.0);
    QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, "C4"), SWMM_XSECT_STREET,
                                 swmm_street_index(e, "S1"), 0.0, 0.0, 0.0),
             SWMM_OK);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C4"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    dlg.show(); // the drawing is dragged
    QVERIFY(QTest::qWaitForWindowActive(&dlg));
    auto *picker = dlg.findChild<LabeledPickerCombo *>(QStringLiteral("xsectStreetPicker"));
    auto *local = dlg.findChild<QUndoStack *>(QStringLiteral("xsectStreetUndo"));
    auto *session = dlg.findChild<DataObjectDraftSession *>();
    QVERIFY(picker && local && session);
    QVERIFY(picker->combo()->findText(QStringLiteral("S2")) >= 0);
    const auto pick = [&](const char *name) { picker->setCurrentText(QString::fromLatin1(name)); };
    const auto shown = [&]() -> StreetProvider * {
        auto *s = qobject_cast<StreetSection *>(geometryEditor(dlg)->source());
        return s ? s->street() : nullptr;
    };
    QVERIFY(shown() && shown()->curbHeight() == 0.15);
    // No other conduit is drawn from S1.
    auto *users = dlg.findChild<QLabel *>(QStringLiteral("xsectCurveUsers"));
    QVERIFY(users && !users->isVisibleTo(&dlg));

    // Not edited, S1's draft follows a change made elsewhere (the Street editor).
    s1->setCurbHeight(0.3);
    pick("S2");
    QCOMPARE(shown()->crownWidth(), 10.0);
    pick("S1");
    QCOMPARE(shown()->curbHeight(), 0.3);
    QVERIFY(!session->hasDraft()); // following the model is not an edit

    // A drag undone leaves the draft as seeded, so it follows the model again; the undone step,
    // recorded on the street before, cannot be redone. (Another shape and back draws S1 again.)
    openswmmvis::sectionview::SectionGeometryCanvas *drawing = geometryEditor(dlg)->canvas();
    drawing->setSnapToGrid(false);
    drawing->zoomToExtents();
    dragOn(drawing, drawing->mapFromModel({0.0, 0.3}), drawing->mapFromModel({0.0, 0.4}));
    local->undo();
    QCOMPARE(local->count(), 1);
    s1->setCurbHeight(0.33);
    auto *list = dlg.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
    QVERIFY(list);
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_RECT_OPEN));
    list->setCurrentRow(shapeRow(list, SWMM_XSECT_STREET));
    QCOMPARE(shown()->curbHeight(), 0.33);
    QCOMPARE(local->count(), 0);

    // Edited, it is kept until Apply or Revert; another street's steps are a new Undo.
    drawing->zoomToExtents();
    dragOn(drawing, drawing->mapFromModel({0.0, 0.33}), drawing->mapFromModel({0.0, 0.4}));
    QCOMPARE(local->count(), 1);
    pick("S2");
    QCOMPARE(local->count(), 0);
    s1->setCurbHeight(0.2);
    pick("S1");
    QVERIFY(near(shown()->curbHeight(), 0.4));

    // Convert to POLYGON takes the street as drawn: 0.4 deep at the curb, not the model's 0.2.
    QVERIFY(convertButton(dlg) && convertButton(dlg)->isEnabled());
    convertButton(dlg)->click();
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_POLYGON));
    openswmmvis::sectiongeometry::SectionFullProperties full;
    QVERIFY(geometryEditor(dlg)->source()->fullProperties(&full));
    QVERIFY2(near(full.depth, 0.4, 1e-6), qPrintable(QString::number(full.depth)));

    // Revert drops the draft: S1 is the model's again.
    draftFooter(dlg)->revertButton()->click();
    QCOMPARE(currentShape(dlg), int(SWMM_XSECT_STREET));
    QCOMPARE(shown()->curbHeight(), 0.2);

    // A street removed elsewhere while its draft is edited is refused by Apply.
    pick("S2");
    drawing->zoomToExtents();
    dragOn(drawing, drawing->mapFromModel({0.0, 0.5}), drawing->mapFromModel({0.0, 0.6}));
    QVERIFY(near(shown()->curbHeight(), 0.6));
    streets->remove(s2);
    QVERIFY(applyDraft(dlg));
    QCOMPARE(session->state(), DataObjectDraftSession::State::Rejected);
    QVERIFY2(session->message().contains(QStringLiteral("S2")) &&
                 session->message().contains(QStringLiteral("removed")),
             qPrintable(session->message()));
}

void TestSectionGeometryLink::streetEditorsRebuildTheirConduits_data()
{
    QTest::addColumn<QString>("editor");
    QTest::newRow("street-editor") << QStringLiteral("street-editor");
    QTest::newRow("data-table") << QStringLiteral("data-table");
    QTest::newRow("cross-section-dialog") << QStringLiteral("cross-section-dialog");
}

void TestSectionGeometryLink::streetEditorsRebuildTheirConduits()
{
    using openswmmvis::street::StreetProvider;
    using openswmmvis::street::StreetRegistry;
    QFETCH(QString, editor);
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    auto *streets = qobject_cast<StreetRegistry *>(layer->ensureStreetRegistry());
    StreetProvider *s1 = streets ? streets->findByName(QStringLiteral("S1")) : nullptr;
    QVERIFY(s1);
    // C3 and C4 are drawn from S1 (a curb 0.15 high); C5 from another street, S2.
    const int s1Index = swmm_street_index(e, "S1");
    for (const char *link : {"C3", "C4"})
        QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, link), SWMM_XSECT_STREET, s1Index, 0.0,
                                     0.0, 0.0),
                 SWMM_OK);
    StreetProvider *s2 = streets->create(QStringLiteral("S2"));
    QVERIFY(s2);
    s2->setCrownWidth(10.0);
    QCOMPARE(streets->saveToEngine(e, QStringLiteral("S2")), 1);
    QCOMPARE(swmm_link_set_xsect(e, swmm_link_index(e, "C5"), SWMM_XSECT_STREET,
                                 swmm_street_index(e, "S2"), 0.0, 0.0, 0.0),
             SWMM_OK);
    const double area = fullArea(e, "C4");
    const double otherArea = fullArea(e, "C5");
    QVERIFY(area > 0.0 && otherArea > 0.0);
    QCOMPARE(fullArea(e, "C3"), area);
    QSignalSpy changed(layer.get(), &SWMMModelLayer::attributeChanged);
    const auto announced = [&changed] {
        QStringList ids;
        for (const QList<QVariant> &args : std::as_const(changed))
            ids << args.at(0).toString();
        changed.clear();
        return ids;
    };
    // What a view reading C3 whenever it is announced sees: announced after the engine write.
    QList<double> seen;
    QObject context;
    connect(layer.get(), &SWMMModelLayer::attributeChanged, &context, [&](const QString &id) {
        if (id == QStringLiteral("C3"))
            seen << fullArea(e, "C3");
    });
    const auto allSeen = [&seen](double expected) {
        bool all = !seen.isEmpty();
        for (double a : std::as_const(seen))
            all = all && near(a, expected, 1e-12 * expected);
        seen.clear();
        return all;
    };

    // S1's curb raised from 0.15 to 0.25 in the Street editor (Apply), in the Data tab, or as the
    // cross-section dialog's Apply and Undo write it.
    const StreetProvider::Params before = s1->params();
    StreetProvider::Params after = before;
    after.curbHeight = 0.25;
    QUndoStack undo;
    std::unique_ptr<openswmmvis::ui::StreetEditorDialog> dialog;
    DataObjectAttributeTableModel table;
    if (editor == QStringLiteral("street-editor")) {
        dialog = std::make_unique<openswmmvis::ui::StreetEditorDialog>(streets, layer.get());
        dialog->setUndoStack(&undo);
        dialog->openForStreet(QStringLiteral("S1"));
        dialog->show();
        QDoubleSpinBox *curb = nullptr;
        for (auto *label : dialog->findChildren<QLabel *>())
            if (label->text().remove(QLatin1Char('&')) == QStringLiteral("Curb Height"))
                curb = qobject_cast<QDoubleSpinBox *>(label->buddy());
        QVERIFY(curb);
        curb->setValue(0.25);
        QTRY_VERIFY(dialog->draftSession()->hasDraft());
        QVERIFY2(dialog->draftSession()->apply(), qPrintable(dialog->draftSession()->message()));
        QCOMPARE(undo.count(), 1);
    } else if (editor == QStringLiteral("data-table")) {
        table.setUndoStack(&undo);
        table.setSource(layer.get(), SWMMModelLayer::DataStreets);
        int column = -1;
        const auto specs = table.columnSpecs();
        for (int i = 0; i < specs.size(); ++i)
            if (specs[i].key == QStringLiteral("curbHeight"))
                column = i;
        const QModelIndex cell = table.index(table.rowForName(QStringLiteral("S1")), column);
        QVERIFY(cell.isValid());
        QVERIFY(table.setData(cell, 0.25));
        QCOMPARE(undo.count(), 1);
    } else {
        streets->writeStreet(s1, after);
    }
    QVERIFY(near(engineCurbHeight(e, "S1"), 0.25));

    // C3 and C4 are built from the new S1, as a conduit set on S1 now is (C2, the reference), and
    // announced; C5 is left alone.
    QStringList ids = announced();
    QVERIFY2(ids.contains(QStringLiteral("C3")) && ids.contains(QStringLiteral("C4")) &&
                 !ids.contains(QStringLiteral("C5")),
             qPrintable(ids.join(u' ')));
    QCOMPARE(
        swmm_link_set_xsect(e, swmm_link_index(e, "C2"), SWMM_XSECT_STREET, s1Index, 0.0, 0.0, 0.0),
        SWMM_OK);
    const double rebuilt = fullArea(e, "C2");
    QVERIFY2(rebuilt > 1.2 * area, qPrintable(QStringLiteral("%1 vs %2").arg(rebuilt).arg(area)));
    QVERIFY2(near(fullArea(e, "C3"), rebuilt, 1e-12 * rebuilt),
             qPrintable(QString::number(fullArea(e, "C3"))));
    QVERIFY2(near(fullArea(e, "C4"), rebuilt, 1e-12 * rebuilt),
             qPrintable(QString::number(fullArea(e, "C4"))));
    QCOMPARE(fullArea(e, "C5"), otherArea);
    QVERIFY(allSeen(rebuilt));

    // Undo gives S1 and its conduits back, announced.
    announced();
    if (editor == QStringLiteral("cross-section-dialog"))
        streets->writeStreet(s1, before);
    else
        undo.undo();
    QVERIFY(near(engineCurbHeight(e, "S1"), 0.15));
    QVERIFY(near(fullArea(e, "C3"), area, 1e-12 * area));
    QVERIFY(near(fullArea(e, "C4"), area, 1e-12 * area));
    QCOMPARE(fullArea(e, "C5"), otherArea);
    ids = announced();
    QVERIFY2(ids.contains(QStringLiteral("C3")) && ids.contains(QStringLiteral("C4")) &&
                 !ids.contains(QStringLiteral("C5")),
             qPrintable(ids.join(u' ')));
    QVERIFY(allSeen(area));
}

void TestSectionGeometryLink::streetSaveLeavesTheRebuildToTheEngine()
{
    using openswmmvis::street::StreetProvider;
    using openswmmvis::street::StreetRegistry;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    auto *streets = qobject_cast<StreetRegistry *>(layer->ensureStreetRegistry());
    StreetProvider *s1 = streets ? streets->findByName(QStringLiteral("S1")) : nullptr;
    QVERIFY(s1);
    const int s1Index = swmm_street_index(e, "S1");
    QCOMPARE(
        swmm_link_set_xsect(e, swmm_link_index(e, "C3"), SWMM_XSECT_STREET, s1Index, 0.0, 0.0, 0.0),
        SWMM_OK);
    const double area = fullArea(e, "C3");
    QVERIFY(area > 0.0);

    // The registry sets no STREET conduit again: an opened model rebuilds the ones drawn from a
    // street whose values change (HydroCouple/openswmm.engine#319), here through a write that
    // bypasses the registry.
    {
        const QSignalBlocker quiet(s1);
        s1->setCurbHeight(0.25);
    }
    QCOMPARE(swmm_street_set_params(e, s1Index, s1->crownWidth(), s1->curbHeight(),
                                    s1->crossSlope(), s1->roadRoughness(), s1->gutterDepression(),
                                    s1->gutterWidth(), s1->sides(), s1->backingWidth(),
                                    s1->backingSlope(), s1->backingRoughness()),
             SWMM_OK);
    const double raised = fullArea(e, "C3");
    QVERIFY2(raised > 1.2 * area, qPrintable(QString::number(raised)));

    // A save that leaves the engine's S1 as it was leaves C3 as it is.
    QCOMPARE(streets->saveToEngine(e, QStringLiteral("S1")), 1);
    QCOMPARE(fullArea(e, "C3"), raised);

    // A save that changes it rebuilds C3.
    {
        const QSignalBlocker quiet(s1);
        s1->setCurbHeight(0.35);
    }
    QCOMPARE(streets->saveToEngine(e, QStringLiteral("S1")), 1);
    QVERIFY2(fullArea(e, "C3") > raised, qPrintable(QString::number(fullArea(e, "C3"))));
}

void TestSectionGeometryLink::dataTabListsTheBoundaries()
{
    namespace sg = openswmmvis::sectiongeometry;
    using openswmmvis::curve::CurveProvider;
    using openswmmvis::ui::CurveEditorDialog;
    using sg::SectionGeometryRegistry;
    using sg::SectionVertex;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    QUndoStack undo;
    DataObjectAttributeTableModel table;
    table.setUndoStack(&undo);
    table.setSource(layer.get(), SWMMModelLayer::DataCurves);
    const auto rows = [&table] {
        QStringList names;
        for (int r = 0; r < table.rowCount(); ++r)
            names << table.objectNameAt(r);
        return names.join(u' ');
    };
    const auto listed = [&layer] {
        QStringList names;
        for (int r = 0; r < layer->dataObjectCount(SWMMModelLayer::DataCurves); ++r)
            names << layer->dataObjectNameAt(SWMMModelLayer::DataCurves, r);
        return names.join(u' ');
    };
    const auto column = [&table](const char *key) {
        const auto specs = table.columnSpecs();
        for (int c = 0; c < specs.size(); ++c)
            if (specs[c].key == QLatin1String(key))
                return c;
        return -1;
    };
    const auto cell = [&table](const char *name, int c) {
        return table.index(table.rowForName(QString::fromLatin1(name)), c);
    };

    // The table curves, then the XPOLYGON curves, as the Object Browser lists them.
    QCOMPARE(rows(), QStringLiteral("FIRST SH1 PCIRC PCHAN PASYM"));
    QCOMPARE(rows(), listed());
    const int type = column("type"), samples = column("pointCount"), records = column("records"),
              vertices = column("vertexCount"), links = column("links");
    QVERIFY(type >= 0 && samples >= 0 && records >= 0 && vertices >= 0 && links >= 0);

    // A boundary: its type, its vertex count and the POLYGON links drawn from it, read-only; a
    // table curve's sample count and detailed properties do not apply to it.
    QCOMPARE(cell("PCIRC", type).data().toString(), QStringLiteral("XPolygon (section boundary)"));
    QCOMPARE(cell("PCIRC", vertices).data().toInt(), 4);
    QCOMPARE(cell("PCIRC", links).data().toString(), QStringLiteral("C1"));
    QCOMPARE(cell("PCHAN", links).data().toString(), QStringLiteral("C2"));
    for (int c : {type, vertices, links})
        QVERIFY(!(table.flags(cell("PCIRC", c)) & Qt::ItemIsEditable));
    QVERIFY(!table.cellApplies(table.rowForName(QStringLiteral("PCIRC")), samples));
    QVERIFY(!table.cellApplies(table.rowForName(QStringLiteral("PCIRC")), records));
    QVERIFY(!cell("PCIRC", records).data(Qt::EditRole).isValid());
    // A table curve as before; the boundary columns do not apply to it.
    QCOMPARE(cell("SH1", type).data().toString(),
             CurveProvider::typeLabel(openswmmvis::curve::CurveType::Shape));
    QCOMPARE(cell("SH1", samples).data().toInt(), 3);
    QVERIFY(cell("SH1", records).data(Qt::EditRole).isValid());
    QVERIFY(!table.cellApplies(table.rowForName(QStringLiteral("SH1")), vertices));
    QVERIFY(!table.cellApplies(table.rowForName(QStringLiteral("SH1")), links));

    // No table-curve record reaches a boundary: none is read, none is written.
    QVERIFY(DataObjectAttributeTableModel::dataRecord(layer.get(), SWMMModelLayer::DataCurves,
                                                      QStringLiteral("PCIRC"))
                .isEmpty());
    const QVector<SectionVertex> kept =
        SectionGeometryRegistry::engineCurveVertices(e, QStringLiteral("PCIRC"));
    QCOMPARE(kept.size(), 4);
    QString why;
    QVERIFY(!DataObjectAttributeTableModel::applyRecord(
        layer.get(), SWMMModelLayer::DataCurves, QStringLiteral("PCIRC"), {},
        {{QStringLiteral("point/0"), 1.0}}, &undo, &why));
    QVERIFY(SectionGeometryRegistry::engineCurveVertices(e, QStringLiteral("PCIRC")) == kept);
    QCOMPARE(undo.count(), 0);

    // The table follows the model: a vertex added to PCHAN, a link drawn from PCIRC, a rename, a
    // new boundary and a removed one.
    auto *sections =
        qobject_cast<SectionGeometryRegistry *>(layer->ensureSectionGeometryRegistry());
    QVERIFY(sections);
    QSignalSpy changed(&table, &QAbstractItemModel::dataChanged);
    const auto changedRow = [&changed](int row) {
        bool hit = false;
        for (const QList<QVariant> &args : std::as_const(changed))
            hit = hit || (args.at(0).toModelIndex().row() <= row &&
                          args.at(1).toModelIndex().row() >= row);
        changed.clear();
        return hit;
    };
    sg::SectionGeometryProvider *pchan = sections->findByName(QStringLiteral("PCHAN"));
    QVERIFY(pchan && pchan->insertVertex(2, SectionVertex{0.0, 0.0, 0.0}) >= 0);
    QVERIFY(changedRow(table.rowForName(QStringLiteral("PCHAN")))); // the edit, before any save
    QCOMPARE(cell("PCHAN", vertices).data().toInt(), 5);
    QCOMPARE(sections->saveToEngine(e, QStringLiteral("PCHAN")), 1);
    QCOMPARE(swmm_link_set_xsect(
                 e, swmm_link_index(e, "C3"), SWMM_XSECT_POLYGON, 1.0, 0.0,
                 SectionGeometryRegistry::engineCurveIndex(e, QStringLiteral("PCIRC")), 0.0),
             SWMM_OK);
    emit layer->attributeChanged(QStringLiteral("C3"));
    QVERIFY(changedRow(table.rowForName(QStringLiteral("PCIRC"))));
    QCOMPARE(cell("PCIRC", links).data().toString(), QStringLiteral("C1, C3"));
    QVERIFY(
        sections->rename(sections->findByName(QStringLiteral("PCIRC")), QStringLiteral("PROUND")));
    QTRY_COMPARE(rows(), QStringLiteral("FIRST SH1 PROUND PCHAN PASYM"));
    QCOMPARE(rows(), listed());
    QCOMPARE(cell("PROUND", links).data().toString(), QStringLiteral("C1, C3"));
    QVERIFY(sections->create(QStringLiteral("PNEW")));
    QTRY_COMPARE(rows(), QStringLiteral("FIRST SH1 PROUND PCHAN PASYM PNEW"));
    QCOMPARE(rows(), listed());
    sections->remove(sections->findByName(QStringLiteral("PNEW")));
    QTRY_COMPARE(rows(), QStringLiteral("FIRST SH1 PROUND PCHAN PASYM"));

    // A boundary row opens the Curve Editor on that boundary, as the table's Edit does.
    QVERIFY(ComprehensiveEditorRegistry::instance().openForObject(
        SWMMModelLayer::DataCurves, layer.get(), &undo,
        table.objectNameAt(table.rowForName(QStringLiteral("PASYM"))), nullptr));
    CurveEditorDialog *dlg = nullptr;
    for (QWidget *w : QApplication::topLevelWidgets())
        if (auto *d = qobject_cast<CurveEditorDialog *>(w); d && d->isVisible())
            dlg = d;
    QVERIFY(dlg);
    auto *editor = dlg->findChild<SectionGeometryEditor *>(QStringLiteral("curve_sectionEditor"));
    QVERIFY(editor && editor->isVisible() && editor->provider());
    QVERIFY(editor->provider()->vertices() ==
            sections->findByName(QStringLiteral("PASYM"))->vertices());
    QPointer<CurveEditorDialog> closing = dlg;
    dlg->close();
    QTRY_VERIFY(!closing);
}

void TestSectionGeometryLink::dataTabDetailsSkipTheBoundaries()
{
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    AttributeTablePanel panel;
    panel.resize(1200, 650);
    panel.setProject(layer.get(), nullptr);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.showDataCategory(SWMMModelLayer::DataCurves);
    auto *view = panel.findChild<QTableView *>();
    QVERIFY(view);
    QAbstractItemModel *model = view->model();
    QTRY_COMPARE(model->rowCount(), 5);
    int records = -1;
    for (int c = 0; c < model->columnCount(); ++c)
        if (model->headerData(c, Qt::Horizontal).toString() ==
            QStringLiteral("Detailed properties"))
            records = c;
    QVERIFY(records >= 0);
    // Columns wider than the panel, whatever widths earlier runs saved: the clicked cell is
    // scrolled into view.
    for (int c = 0; c < model->columnCount(); ++c)
        view->horizontalHeader()->resizeSection(c, 300);
    const auto rowOf = [&](const QString &name) {
        for (int r = 0; r < model->rowCount(); ++r)
            if (model->index(r, 0).data().toString() == name)
                return r;
        return -1;
    };
    // With every row selected, the detailed properties of the table curves (FIRST, SH1) open, not
    // of the boundaries; on a boundary row there are none to open.
    const auto details = [&](const QString &name) {
        view->selectAll();
        const QModelIndex clicked = model->index(rowOf(name), records);
        view->scrollTo(clicked);
        const QPoint pos = view->visualRect(clicked).center();
        if (!clicked.isValid() || view->indexAt(pos) != clicked)
            return QStringLiteral("cell not under the click");
        QString text;
        QTimer::singleShot(0, &panel, [&] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!menu)
                return;
            for (QAction *action : menu->actions())
                if (action->text().startsWith(QStringLiteral("Edit detailed properties"))) {
                    text = action->text();
                    action->trigger();
                }
            menu->close();
        });
        emit view->customContextMenuRequested(pos);
        return text;
    };
    QCOMPARE(details(QStringLiteral("SH1")),
             QStringLiteral("Edit detailed properties for 2 objects…"));
    auto *dialog = panel.findChild<QDialog *>(QStringLiteral("DataRecordsDialog"));
    QVERIFY(dialog && dialog->isVisible());
    QCOMPARE(dialog->windowTitle(), QStringLiteral("Properties — 2 selected"));
    dialog->close();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(details(QStringLiteral("PASYM")).isEmpty());
}

void TestSectionGeometryLink::exportWritesEveryOutline()
{
    namespace sg = openswmmvis::sectiongeometry;
    using namespace openswmmvis::sectionview;
    auto layer = openLayer(dataPath(QStringLiteral("section_view_dock.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    const QString dir = QDir::cleanPath(
        QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
            .absoluteFilePath(QStringLiteral("../../output/section_outline_export")));
    QVERIFY(QDir().mkpath(dir));
    // The outline the drawing shows, in project units, each corner once.
    const auto drawn = [](sg::SectionSource *source) -> QVector<sg::SectionVertex> {
        if (auto *boundary = qobject_cast<sg::SectionGeometryProvider *>(source))
            return boundary->vertices();
        QVector<sg::SectionVertex> vs;
        if (auto *shape = qobject_cast<ParametricSection *>(source))
            vs = outlineBoundary(shape->outline());
        else if (auto *points = qobject_cast<SectionPoints *>(source))
            for (const sg::SectionVertex &v : points->boundary())
                vs << sg::SectionVertex{v.x * points->scale(), v.y * points->scale(), v.bulge};
        QVector<sg::SectionVertex> corners;
        for (const sg::SectionVertex &v : std::as_const(vs)) {
            if (corners.isEmpty() || corners.back().x != v.x || corners.back().y != v.y)
                corners << v;
            else
                corners.back().bulge = v.bulge;
        }
        while (corners.size() > 1 && corners.front().x == corners.back().x &&
               corners.front().y == corners.back().y)
            corners.removeLast();
        return corners;
    };
    // One conduit per kind: a POLYGON boundary, a standard shape, a transect, a shape curve (full
    // depth 2 m, the curve's 1 times geom1) and a street. A closed shape's or a transect's outline
    // spans the engine's full depth.
    struct Kind {
        const char *link;
        bool boundary;
        bool spansDepth;
    };
    for (const Kind &kind :
         {Kind{"C1", true, false}, Kind{"C2", false, true}, Kind{"C3", false, true},
          Kind{"C4", false, true}, Kind{"C5", false, false}}) {
        const QString link = QString::fromLatin1(kind.link);
        SWMMLinkPropertyAdapter adapter(e, link);
        adapter.setModelLayer(layer.get());
        LinkCompoundEditDialog dlg(adapter.xsectionRef());
        dlg.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dlg));
        SectionGeometryEditor *editor = geometryEditor(dlg);
        QVERIFY2(editor && editor->source(), kind.link);
        auto *importButton =
            editor->findChild<QPushButton *>(QStringLiteral("sectionImportButton"));
        auto *exportButton =
            editor->findChild<QPushButton *>(QStringLiteral("sectionExportButton"));
        QVERIFY(importButton && exportButton);
        QVERIFY2(exportButton->isVisible(), kind.link);
        QCOMPARE(importButton->isVisible(), kind.boundary);
        const QVector<sg::SectionVertex> expected = drawn(editor->source());
        QVERIFY2(expected.size() >= 3, kind.link);
        for (const QString &suffix : {QStringLiteral(".csv"), QStringLiteral(".dxf")}) {
            const QString path = QDir(dir).filePath(link + suffix);
            QFile::remove(path);
            QString error;
            QVERIFY2(editor->exportBoundary(path, &error), qPrintable(error));
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray bytes = file.readAll();
            QVector<sg::SectionVertex> read;
            if (suffix == QStringLiteral(".csv")) {
                read = sg::readBoundaryCsv(QString::fromUtf8(bytes), &error);
                // The file itself holds each corner once: the reader would drop a closing repeat.
                QCOMPARE(
                    QString::fromUtf8(bytes).split(QLatin1Char('\n'), Qt::SkipEmptyParts).size(),
                    expected.size() + 1);
            } else {
                const QVector<sg::DxfPolyline> lines = sg::readBoundaryDxf(bytes, &error);
                if (lines.size() == 1)
                    read = lines.first().vertices;
            }
            QVERIFY2(read.size() == expected.size(),
                     qPrintable(QStringLiteral("%1: %2 vertices read, %3 drawn (%4)")
                                    .arg(path)
                                    .arg(read.size())
                                    .arg(expected.size())
                                    .arg(error)));
            for (qsizetype i = 0; i < read.size(); ++i) {
                QCOMPARE(read[i].x, expected[i].x);
                QCOMPARE(read[i].y, expected[i].y);
                QCOMPARE(read[i].bulge, expected[i].bulge);
            }
        }
        if (kind.spansDepth) {
            double low = expected.first().y, high = low;
            for (const sg::SectionVertex &v : expected) {
                low = std::min(low, v.y);
                high = std::max(high, v.y);
            }
            const double depth = editorDepth(dlg);
            QVERIFY2(std::abs((high - low) - depth) <= 1e-9 * depth,
                     qPrintable(QStringLiteral("%1: outline height %2, full depth %3")
                                    .arg(link)
                                    .arg(high - low)
                                    .arg(depth)));
        }
    }
}

// Issue #19: a line feature of a GIS file imported into a POLYGON conduit opens the channel. The
// Open channel box follows the import and its Undo, so Apply saves what the editor shows.
void TestSectionGeometryLink::gisImportOpensTheChannel()
{
    namespace sg = openswmmvis::sectiongeometry;
    const QString gpkg = sectiongisfixture::buildSectionsGpkg(
        QDir::cleanPath(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
                            .absoluteFilePath(QStringLiteral("../../output/section_gis_import"))));
    QVERIFY2(!gpkg.isEmpty(), "sections.gpkg could not be built from the GeoJSON fixtures");
    auto layer = openLayer(dataPath(QStringLiteral("section_view_dock.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    MapCanvas canvas;
    layer->setEditCanvas(&canvas);
    SWMMLinkPropertyAdapter adapter(e, QStringLiteral("C1"));
    adapter.setModelLayer(layer.get());
    LinkCompoundEditDialog dlg(adapter.xsectionRef());
    dlg.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dlg));
    auto *open = dlg.findChild<QCheckBox *>(QStringLiteral("xsectOpenChannel"));
    auto *undo = dlg.findChild<QUndoStack *>(QStringLiteral("xsectGeometryUndo"));
    SectionGeometryEditor *editor = geometryEditor(dlg);
    QVERIFY(open && undo && editor);
    QVERIFY(!open->isChecked());
    QTRY_VERIFY(editor->canvas()->width() > 0);

    // PROFILE, a 2D line in section coordinates: read as X and Y, built as a transect.
    sectiongisfixture::DialogSeen seen;
    sectiongisfixture::answerGisImport(QStringLiteral("shapes"), 3, true, &seen);
    QString error;
    QVERIFY2(editor->importBoundary(gpkg, &error), qPrintable(error));
    QVERIFY(seen.shown);
    QCOMPARE(seen.features.value(3), QStringLiteral("PROFILE"));
    QCOMPARE(seen.axes, int(sg::GisSectionAxes::XY));
    QVERIFY(!seen.distanceZEnabled);
    const QVector<sg::SectionVertex> profile{
        {0, 3, 0}, {2, 0.5, 0}, {4, 0, 0}, {6, 1, 0}, {6, 3, 0}};
    auto *shown = qobject_cast<sg::SectionGeometryProvider *>(editor->source());
    QVERIFY(shown && shown->vertices() == profile);
    QVERIFY(open->isChecked());
    QCOMPARE(undo->count(), 1);
    undo->undo();
    QVERIFY(!open->isChecked());
    undo->redo();
    QVERIFY(open->isChecked());

    QVERIFY(applyDraft(dlg));
    const Section s = section(e, "C1");
    QCOMPARE(s.shape, int(SWMM_XSECT_POLYGON));
    QCOMPARE(s.g[1], 1.0);
    QVERIFY(sg::SectionGeometryRegistry::engineCurveVertices(e, s.curve) == profile);
}

void TestSectionGeometryLink::curveEditorListsTheBoundaries()
{
    using openswmmvis::ui::CurveEditorDialog;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    QUndoStack undo;
    const ComprehensiveEditorRegistry::Entry *entry =
        ComprehensiveEditorRegistry::instance().find(SWMMModelLayer::DataCurves);
    QVERIFY(entry && entry->openBrowse && entry->openCreateNew && entry->openForObject);
    // Each way into the Curve Editor lists the model's XPOLYGON curves beside its table curves.
    const auto listsBoundaries = [](const char *how) {
        CurveEditorDialog *dlg = nullptr;
        for (QWidget *w : QApplication::topLevelWidgets())
            if (auto *d = qobject_cast<CurveEditorDialog *>(w); d && d->isVisible())
                dlg = d;
        QVERIFY2(dlg, how);
        QStringList names;
        for (int r = 0; r < dlg->listView()->model()->rowCount(); ++r)
            names << dlg->listView()->model()->index(r, 0).data().toString();
        QVERIFY2(names.contains(QStringLiteral("SH1")) && names.contains(QStringLiteral("PCHAN")),
                 qPrintable(QStringLiteral("%1: %2").arg(how, names.join(u' '))));
        QPointer<CurveEditorDialog> closing = dlg;
        dlg->close();
        QTRY_VERIFY(!closing);
    };
    entry->openBrowse(layer.get(), &undo, nullptr);
    listsBoundaries("browse");
    entry->openCreateNew(layer.get(), &undo, nullptr);
    listsBoundaries("create new");
    QVERIFY(ComprehensiveEditorRegistry::instance().openForObject(
        SWMMModelLayer::DataCurves, layer.get(), &undo, QStringLiteral("SH1"), nullptr));
    listsBoundaries("for an object");
}

// The Object Browser's Curves rows hold the table curves and then the XPOLYGON curves, whichever
// source answers (the engine before the registries exist, then the registries). Edit opens the
// Curve Editor on a boundary; Delete removes one as an Undo step.
void TestSectionGeometryLink::objectBrowserListsTheBoundaries()
{
    namespace sg = openswmmvis::sectiongeometry;
    using openswmmvis::ui::CurveEditorDialog;
    using sg::SectionGeometryRegistry;
    using sg::SectionVertex;
    auto layer = openLayer(dataPath(QStringLiteral("polygon_links.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    const auto rows = [&layer] {
        QStringList names;
        for (int r = 0; r < layer->dataObjectCount(SWMMModelLayer::DataCurves); ++r)
            names << layer->dataObjectNameAt(SWMMModelLayer::DataCurves, r);
        return names.join(u' ');
    };
    const QString all = QStringLiteral("FIRST SH1 PCIRC PCHAN PASYM");
    QCOMPARE(rows(), all);
    QVERIFY(layer->ensureCurveRegistry());
    QCOMPARE(rows(), all);
    auto *sections =
        qobject_cast<SectionGeometryRegistry *>(layer->ensureSectionGeometryRegistry());
    QVERIFY(sections);
    QCOMPARE(rows(), all);

    // The tree follows a boundary made elsewhere.
    SWMMObjectTreeModel tree;
    tree.setLayer(layer.get());
    const auto treeRows = [&tree] {
        const QModelIndex parent =
            tree.index(tree.topRowForDataCategory(SWMMModelLayer::DataCurves), 0, QModelIndex());
        QStringList names;
        for (int r = 0; r < tree.rowCount(parent); ++r)
            names << tree.index(r, 0, parent).data().toString();
        return names.join(u' ');
    };
    QCOMPARE(treeRows(), all);
    QVERIFY(sections->create(QStringLiteral("PNEW")));
    QTRY_COMPARE(treeRows(), all + QStringLiteral(" PNEW"));

    // Edit opens the Curve Editor on the boundary, drawn in the section editor.
    QUndoStack undo;
    QVERIFY(ComprehensiveEditorRegistry::instance().openForObject(
        SWMMModelLayer::DataCurves, layer.get(), &undo, QStringLiteral("PCHAN"), nullptr));
    CurveEditorDialog *dlg = nullptr;
    for (QWidget *w : QApplication::topLevelWidgets())
        if (auto *d = qobject_cast<CurveEditorDialog *>(w); d && d->isVisible())
            dlg = d;
    QVERIFY(dlg);
    QCOMPARE(dlg->listView()->currentIndex().data().toString(), QStringLiteral("PCHAN"));
    auto *editor = dlg->findChild<SectionGeometryEditor *>(QStringLiteral("curve_sectionEditor"));
    QVERIFY(editor && editor->isVisible() && editor->provider());
    QVERIFY(editor->provider()->vertices() ==
            sections->findByName(QStringLiteral("PCHAN"))->vertices());
    QPointer<CurveEditorDialog> closing = dlg;
    dlg->close();
    QTRY_VERIFY(!closing);

    // A boundary a link draws from stays (HydroCouple/openswmm.engine#325): C4 leaves PASYM first.
    QVERIFY(!sections->remove(sections->findByName(QStringLiteral("PASYM"))));
    QVERIFY(swmm_table_index(e, "PASYM") >= 0);
    QCOMPARE(
        swmm_link_set_xsect(e, swmm_link_index(e, "C4"), SWMM_XSECT_CIRCULAR, 1.0, 0.0, 0.0, 0.0),
        SWMM_OK);

    // Delete, as the browser's menu does it: one Undo step that brings the vertices back.
    const QVector<SectionVertex> kept =
        SectionGeometryRegistry::engineCurveVertices(e, QStringLiteral("PASYM"));
    QCOMPARE(kept.size(), 4);
    undo.push(new DeleteDataObjectCommand(
        layer.get(), SWMMObjectRef{SWMMObjectRef::Curve, QStringLiteral("PASYM")}, nullptr));
    QVERIFY(!sections->findByName(QStringLiteral("PASYM")));
    QVERIFY(swmm_table_index(e, "PASYM") < 0);
    QTRY_COMPARE(treeRows(), QStringLiteral("FIRST SH1 PCIRC PCHAN PNEW"));
    undo.undo();
    sg::SectionGeometryProvider *back = sections->findByName(QStringLiteral("PASYM"));
    QVERIFY(back && back->vertices() == kept);
    QVERIFY(SectionGeometryRegistry::engineCurveVertices(e, QStringLiteral("PASYM")) == kept);
    QTRY_COMPARE(treeRows(), QStringLiteral("FIRST SH1 PCIRC PCHAN PNEW PASYM")); // back at the end
    undo.redo();
    QVERIFY(!sections->findByName(QStringLiteral("PASYM")));

    // A boundary deleted and another made between two refreshes leave the engine's table count as
    // it was, and the table curve SH1 moves among them in the engine; the rows still follow. C1
    // leaves PCIRC first.
    QCOMPARE(rows(), QStringLiteral("FIRST SH1 PCIRC PCHAN PNEW"));
    QCOMPARE(
        swmm_link_set_xsect(e, swmm_link_index(e, "C1"), SWMM_XSECT_CIRCULAR, 1.2, 0.0, 0.0, 0.0),
        SWMM_OK);
    QVERIFY(sections->remove(sections->findByName(QStringLiteral("PCIRC"))));
    QVERIFY(sections->create(QStringLiteral("PTWO")));
    QCOMPARE(rows(), QStringLiteral("FIRST SH1 PCHAN PNEW PTWO"));
}

namespace
{
//! The Section View dock's parts, found by name.
struct SectionViewParts {
    QStackedWidget *stack = nullptr;
    QWidget *canvasPage = nullptr;
    openswmmvis::sectionview::SectionGeometryCanvas *canvas = nullptr;
    openswmmvis::sectionview::SectionDepthScrubber *scrubber = nullptr;
    openswmmvis::sectionview::SectionStatusStrip *strip = nullptr;
    QLabel *header = nullptr;
    openswmmvis::sectionview::SectionPreviewWidget *preview = nullptr;
    bool ok() const
    {
        return stack && canvasPage && canvas && scrubber && strip && header && preview;
    }
};

SectionViewParts sectionViewParts(QWidget &dock)
{
    using namespace openswmmvis::sectionview;
    SectionViewParts p;
    p.stack = dock.findChild<QStackedWidget *>(QStringLiteral("sectionViewStack"));
    p.canvasPage = dock.findChild<QWidget *>(QStringLiteral("sectionViewCanvasPage"));
    p.canvas = dock.findChild<SectionGeometryCanvas *>(QStringLiteral("sectionViewCanvas"));
    p.scrubber = dock.findChild<SectionDepthScrubber *>(QStringLiteral("sectionViewDepth"));
    p.strip = dock.findChild<SectionStatusStrip *>(QStringLiteral("sectionViewStrip"));
    p.header = dock.findChild<QLabel *>(QStringLiteral("sectionViewHeader"));
    p.preview = dock.findChild<SectionPreviewWidget *>();
    return p;
}

//! The provider's vertices as (x, y) and (bulge, 0) pairs: QPointF compares fuzzily, which is
//! enough to tell two outlines apart.
QVector<QPointF> verticesOf(const openswmmvis::sectiongeometry::SectionGeometryProvider &p)
{
    QVector<QPointF> out;
    for (int i = 0; i < p.vertexCount(); ++i)
        out << QPointF(p.vertexAt(i).x, p.vertexAt(i).y) << QPointF(p.vertexAt(i).bulge, 0.0);
    return out;
}
} // namespace

void TestSectionGeometryLink::sectionViewDrawsLinksOnTheReadOnlyCanvas()
{
    using namespace openswmmvis::sectionview;
    using openswmmvis::sectiongeometry::SectionVertex;
    using openswmmvis::ui::SectionViewPanel;
    auto layer = openLayer(dataPath(QStringLiteral("section_view_dock.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    const auto detach = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
    UnitSystem units; // the project's, as SWMMVis binds it
    units.setFlowUnits(swmm_CMS);
    UnitSystem::setActiveProject(&units);
    SectionViewPanel dock;
    dock.resize(420, 640);
    dock.setProject(layer.get());
    dock.show();
    const SectionViewParts v = sectionViewParts(dock);
    QVERIFY(v.ok());
    QVERIFY(v.canvas->isReadOnly());
    const auto showLink = [&dock](const char *name) {
        dock.showObject(int(SWMMObjectRef::Link), QString::fromLatin1(name));
    };

    // POLYGON: the boundary the engine compiled, its arc included, at true size.
    showLink("C1");
    QCOMPARE(v.stack->currentWidget(), v.canvasPage);
    QVERIFY(v.canvas->provider());
    int n = 0, open = 1;
    QCOMPARE(swmm_link_get_section_boundary(e, swmm_link_index(e, "C1"), nullptr, nullptr, nullptr,
                                            &n, &open),
             SWMM_OK);
    QCOMPARE(v.canvas->provider()->vertexCount(), n);
    QCOMPARE(v.canvas->provider()->isOpen(), open != 0);
    QCOMPARE(v.canvas->provider()->scale(), 1.0);
    QCOMPARE(v.canvas->provider()->unitSystem(), 1); // built in the project's units, SI
    bool arc = false;
    for (int i = 0; i < n; ++i)
        arc |= v.canvas->provider()->vertexAt(i).bulge != 0.0;
    QVERIFY(arc);
    // The header names the link, its shape and curve, and both ends' invert and crown.
    const QString head = v.header->text();
    for (const QString &part :
         {QStringLiteral("C1"), QStringLiteral("POLYGON — PARCH"),
          QStringLiteral("Invert El. 10.00 / 9.00 m"), QStringLiteral("Crown El. 12.00 / 11.00 m")})
        QVERIFY2(head.contains(part), qPrintable(head));
    // The strip has the section's full values; the scrubber fills the drawing.
    bool full = false;
    for (const QLabel *label : v.strip->findChildren<QLabel *>())
        full |= label->text().startsWith(QStringLiteral("Full depth"));
    QVERIFY(full);
    v.scrubber->setDepth(0.5);
    QCOMPARE(v.canvas->waterDepth(), 0.5);
    // Nothing done on the drawing reaches the section: a drag on a vertex moves nothing.
    const QVector<QPointF> before = verticesOf(*v.canvas->provider());
    const SectionVertex corner = v.canvas->provider()->vertexAt(1);
    const QPointF at = v.canvas->mapFromModel({corner.x, corner.y});
    QTest::mousePress(v.canvas, Qt::LeftButton, {}, at.toPoint());
    QTest::mouseMove(v.canvas, (at + QPointF(20, -20)).toPoint());
    QTest::mouseRelease(v.canvas, Qt::LeftButton, {}, (at + QPointF(20, -20)).toPoint());
    QCOMPARE(verticesOf(*v.canvas->provider()), before);

    // A standard shape at the link's values; IRREGULAR, CUSTOM and STREET through their
    // transect, shape curve and street.
    showLink("C2");
    QCOMPARE(v.stack->currentWidget(), v.canvasPage);
    QVERIFY(v.canvas->parametricSection());
    QCOMPARE(v.canvas->parametricSection()->shape(), int(SWMM_XSECT_CIRCULAR));
    QCOMPARE(v.canvas->parametricSection()->geom(1), 1.0);
    QVERIFY(v.header->text().contains(QStringLiteral("C2")));
    showLink("C3");
    QCOMPARE(v.stack->currentWidget(), v.canvasPage);
    QVERIFY(dynamic_cast<TransectPoints *>(v.canvas->points()));
    QCOMPARE(v.canvas->points()->vertices().size(), 4);
    showLink("C4");
    QVERIFY(dynamic_cast<ShapePoints *>(v.canvas->points()));
    showLink("C5");
    QVERIFY(dynamic_cast<StreetSection *>(v.canvas->points()));

    // V:H: the true shape by default, even for a flat street; Auto is the canvas's own ratio; a
    // ratio picked is held; the profile keeps its own.
    QCOMPARE(v.canvas->verticalExaggeration(), 1.0);
    dock.setVerticalExaggeration(0.0);
    QVERIFY(v.canvas->verticalExaggeration() > 1.0);
    dock.setVerticalExaggeration(5.0);
    QCOMPARE(v.canvas->verticalExaggeration(), 5.0);
    dock.setMode(SectionViewPanel::Mode::Profile);
    QCOMPARE(v.stack->currentWidget(), v.preview);
    QCOMPARE(dock.verticalExaggeration(), 10.0);
    dock.setVerticalExaggeration(20.0);
    QCOMPARE(v.canvas->verticalExaggeration(), 5.0);
    dock.setMode(SectionViewPanel::Mode::Section);
    QCOMPARE(v.stack->currentWidget(), v.canvasPage);
    QCOMPARE(v.canvas->verticalExaggeration(), 5.0);

    // Pumps and DUMMY links keep the painted drawing and its reason; so does a node.
    showLink("P1");
    QCOMPARE(v.stack->currentWidget(), v.preview);
    QCOMPARE(v.preview->model().emptyText, QStringLiteral("Pumps have no cross-section."));
    showLink("C6");
    QCOMPARE(v.stack->currentWidget(), v.preview);
    QCOMPARE(v.preview->model().emptyText, QStringLiteral("DUMMY sections carry no geometry."));
    dock.showObject(int(SWMMObjectRef::Node), QStringLiteral("J1"));
    QCOMPARE(v.stack->currentWidget(), v.preview);
    QVERIFY(!v.preview->model().polys.isEmpty());
    // Nothing selected: the placeholder, whatever was shown before.
    showLink("C1");
    dock.clearSelection();
    QCOMPARE(v.stack->currentWidget(), v.preview);
}

void TestSectionGeometryLink::sectionViewFollowsTheLinkAndItsSource()
{
    using namespace openswmmvis::sectionview;
    using openswmmvis::sectiongeometry::SectionVertex;
    namespace sg = openswmmvis::sectiongeometry;
    using openswmmvis::ui::SectionViewPanel;
    auto layer = openLayer(dataPath(QStringLiteral("section_view_dock.inp")));
    QVERIFY(layer);
    SWMM_Engine e = layer->engine();
    const auto detach = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
    UnitSystem units; // the project's, as SWMMVis binds it
    units.setFlowUnits(swmm_CMS);
    UnitSystem::setActiveProject(&units);
    SectionViewPanel dock;
    dock.resize(420, 640);
    dock.setProject(layer.get());
    dock.show();
    const SectionViewParts v = sectionViewParts(dock);
    QVERIFY(v.ok());
    dock.showObject(int(SWMMObjectRef::Link), QStringLiteral("C1"));
    QVERIFY(v.canvas->provider());
    const double fitted = v.canvas->pixelsPerUnit();
    QWheelEvent wheel(QPointF(100, 100), v.canvas->mapToGlobal(QPointF(100, 100)), QPoint(),
                      QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(v.canvas, &wheel);
    const double zoomed = v.canvas->pixelsPerUnit();
    QVERIFY(zoomed > fitted);

    // The curve saved elsewhere (the Curve Editor's Apply) rebuilds C1: the dock draws the new
    // boundary and keeps the view on the same link.
    auto *reg = qobject_cast<sg::SectionGeometryRegistry *>(layer->ensureSectionGeometryRegistry());
    QVERIFY(reg);
    sg::SectionGeometryProvider *parch = reg->findByName(QStringLiteral("PARCH"));
    QVERIFY(parch);
    QVERIFY(parch->setAllVertices(
        {{-1.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {1.0, 2.0, 1.0}, {-1.0, 2.0, 0.0}}));
    QCOMPARE(reg->saveToEngine(e, QStringLiteral("PARCH")), 1);
    double top = 0.0;
    for (int i = 0; i < v.canvas->provider()->vertexCount(); ++i)
        top = std::max(top, v.canvas->provider()->vertexAt(i).y);
    QVERIFY2(near(top, 2.0), qPrintable(QString::number(top))); // the roof's springing line
    QCOMPARE(v.canvas->pixelsPerUnit(), zoomed);
    QVERIFY(v.header->text().contains(QStringLiteral("Crown El. 13.00 / 12.00 m")));

    // Another link is a new drawing, fitted; the same link shown again keeps its view.
    dock.showObject(int(SWMMObjectRef::Link), QStringLiteral("C2"));
    dock.showObject(int(SWMMObjectRef::Link), QStringLiteral("C1"));
    QVERIFY(v.canvas->pixelsPerUnit() != zoomed);
    const double refitted = v.canvas->pixelsPerUnit();
    QCoreApplication::sendEvent(v.canvas, &wheel);
    const double again = v.canvas->pixelsPerUnit();
    dock.showObject(int(SWMMObjectRef::Link), QStringLiteral("C1"));
    QCOMPARE(v.canvas->pixelsPerUnit(), again);
    QVERIFY(again != refitted);
    // A node shown between: the link is a new drawing again.
    dock.showObject(int(SWMMObjectRef::Node), QStringLiteral("J1"));
    dock.showObject(int(SWMMObjectRef::Link), QStringLiteral("C1"));
    QCOMPARE(v.canvas->pixelsPerUnit(), refitted);

    // An edit of the transect C3 is drawn from reaches the dock too (the engine rebuilds no
    // conduit from it, so no attribute change says so).
    dock.showObject(int(SWMMObjectRef::Link), QStringLiteral("C3"));
    auto *transects =
        qobject_cast<openswmmvis::transect::TransectRegistry *>(layer->ensureTransectRegistry());
    QVERIFY(transects);
    openswmmvis::transect::TransectProvider *t1 = transects->findByName(QStringLiteral("T1"));
    QVERIFY(t1);
    const auto span = [&v] { // 3 m from the bed to the banks, 4 m once the bed is 1 m lower
        double low = 1e9, high = -1e9;
        for (const SectionVertex &p : v.canvas->points()->vertices()) {
            low = std::min(low, p.y);
            high = std::max(high, p.y);
        }
        return high - low;
    };
    QVERIFY2(near(span(), 3.0), qPrintable(QString::number(span())));
    QVERIFY(t1->setElevationAt(1, -1.0));
    QVERIFY2(near(span(), 4.0), qPrintable(QString::number(span())));

    // The link's own values edited (the property grid): a standard shape, and a CUSTOM conduit's
    // full depth, are drawn at them.
    const auto setDepth = [e](const char *link, double depth) {
        const int idx = swmm_link_index(e, link);
        int shape = -1;
        double g[4]{};
        return swmm_link_get_xsect(e, idx, &shape, &g[0], &g[1], &g[2], &g[3]) == SWMM_OK &&
               swmm_link_set_xsect(e, idx, shape, depth, g[1], g[2], g[3]) == SWMM_OK;
    };
    dock.showObject(int(SWMMObjectRef::Link), QStringLiteral("C2"));
    QVERIFY(setDepth("C2", 1.5));
    emit layer->attributeChanged(QStringLiteral("C2"));
    QCOMPARE(v.canvas->parametricSection()->geom(1), 1.5);
    dock.showObject(int(SWMMObjectRef::Link), QStringLiteral("C4"));
    QCOMPARE(v.canvas->points()->scale(), 2.0);
    QVERIFY(setDepth("C4", 3.0));
    emit layer->attributeChanged(QStringLiteral("C4"));
    QCOMPARE(v.canvas->points()->scale(), 3.0);

    // Other units (another project, or FLOW_UNITS changed): the section is drawn in them.
    dock.showObject(int(SWMMObjectRef::Link), QStringLiteral("C5"));
    const auto labeledIn = [&v](const QString &unit) {
        for (const SectionPoints::Dimension &d : v.canvas->points()->dimensions())
            if (d.label.endsWith(unit))
                return true;
        return false;
    };
    const auto fullValues = [&v] {
        return v.strip->findChild<QLabel *>(QStringLiteral("sectionFullValues"))->text();
    };
    const auto depthSuffix = [&v] {
        return v.scrubber->findChild<QDoubleSpinBox *>(QStringLiteral("sectionDepthSpin"))
            ->suffix();
    };
    QVERIFY(labeledIn(QStringLiteral(" m")));
    QVERIFY(!labeledIn(QStringLiteral(" ft")));
    QVERIFY2(fullValues().contains(QStringLiteral(" m ·")), qPrintable(fullValues()));
    QCOMPARE(depthSuffix(), QStringLiteral(" m"));
    units.setFlowUnits(swmm_CFS);
    dock.refresh();
    QVERIFY(labeledIn(QStringLiteral(" ft")));
    QVERIFY2(fullValues().contains(QStringLiteral(" ft ·")), qPrintable(fullValues()));
    QCOMPARE(depthSuffix(), QStringLiteral(" ft"));
    dock.showObject(int(SWMMObjectRef::Link), QStringLiteral("C1"));
    QCOMPARE(v.canvas->provider()->unitSystem(), 0); // US
}

void TestSectionGeometryLink::sectionViewFillsToTheRunsDepth()
{
    using openswmmvis::ui::SectionViewPanel;
    // One run of the model; its report and results stay beside it for review.
    const QString inp = dataPath(QStringLiteral("section_view_results.inp"));
    const QString out = dataPath(QStringLiteral("section_view_results_out.out"));
    QCOMPARE(swmm_engine_run(
                 inp.toUtf8().constData(),
                 dataPath(QStringLiteral("section_view_results_out.rpt")).toUtf8().constData(),
                 out.toUtf8().constData(), nullptr),
             0);
    auto layer = openLayer(inp);
    QVERIFY(layer);
    const auto detach = qScopeGuard([] { UnitSystem::setActiveProject(nullptr); });
    UnitSystem units; // the project's, as SWMMVis binds it
    units.setFlowUnits(swmm_CMS);
    UnitSystem::setActiveProject(&units);
    auto results = std::make_unique<SWMMResultsLayer>(out, layer.get());
    QList<QString> warnings, errors;
    QVERIFY2(results->openResults(warnings, errors), qPrintable(errors.join('\n')));
    QVERIFY(results->totalTimeSteps() >= 12);

    SectionViewPanel dock;
    dock.resize(420, 640);
    dock.setProject(layer.get());
    dock.show();
    const SectionViewParts v = sectionViewParts(dock);
    QVERIFY(v.ok());
    auto *line = dock.findChild<QLabel *>(QStringLiteral("sectionViewResults"));
    QVERIFY(line);
    const auto depthOf = [&results](const char *link) {
        return results->stepValue(1, QStringLiteral("depth"), QString::fromLatin1(link))
            .value_or(-1.0);
    };
    const auto showLink = [&dock](const char *name) {
        dock.showObject(int(SWMMObjectRef::Link), QString::fromLatin1(name));
    };

    // No run bound: no results line, and the scrubber is the user's.
    showLink("C1");
    QVERIFY(line->isHidden());

    // The run's depth at the slider's time fills the section; the line names the run and time.
    results->setCurrentTimeStep(5); // about the inflow's peak
    dock.setResultsLayer(results.get());
    const double peak = depthOf("C1");
    QVERIFY2(peak > 0.05, qPrintable(QString::number(peak)));
    QCOMPARE(v.canvas->waterDepth(), peak);
    QVERIFY(!line->isHidden());
    const QString when = results->currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    QVERIFY2(line->text().contains(results->name()) && line->text().contains(when),
             qPrintable(line->text()));

    // The slider moves: the depth follows. Another link: its own depth at the same time.
    results->setCurrentTimeStep(11);
    QVERIFY(depthOf("C1") != peak);
    QCOMPARE(v.canvas->waterDepth(), depthOf("C1"));
    showLink("C2");
    QCOMPARE(v.canvas->waterDepth(), depthOf("C2"));
    // The slider moved while the profile was shown: back on the section, the depth is the new one.
    dock.setMode(SectionViewPanel::Mode::Profile);
    results->setCurrentTimeStep(5);
    dock.setMode(SectionViewPanel::Mode::Section);
    QCOMPARE(v.canvas->waterDepth(), depthOf("C2"));
    // A re-run read into the same layer, or a live run's last records, say so with no step change:
    // the depth is read again.
    for (const int step : {3, 8}) {
        const double before = v.canvas->waterDepth();
        {
            const QSignalBlocker quiet(results.get());
            results->setCurrentTimeStep(step);
        }
        QVERIFY(depthOf("C2") != before);
        if (step == 3)
            emit results->resultsOpened();
        else
            emit results->resultsFinalized();
        QCOMPARE(v.canvas->waterDepth(), depthOf("C2"));
    }

    // Detached: no line, and the slider no longer moves the water.
    dock.setResultsLayer(nullptr);
    QVERIFY(line->isHidden());
    const double kept = v.canvas->waterDepth();
    results->setCurrentTimeStep(1);
    QVERIFY(depthOf("C2") != kept);
    QCOMPARE(v.canvas->waterDepth(), kept);

    // A run closed while bound leaves nothing behind.
    dock.setResultsLayer(results.get());
    QVERIFY(!line->isHidden());
    results.reset();
    showLink("C1");
    QVERIFY(line->isHidden());
}

QTEST_MAIN(TestSectionGeometryLink)
#include "test_section_geometry_link.moc"
