/**
 * @file      test_scenario_change_views.cpp
 * @brief     Scenario management G6-G8: the change overlay, the compare bar's chips, the Changes
 *            table with its exports and the Change details panel, all reading one ChangeSetModel.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * The compare is screen 01's: C12 added, C3 removed, C6 and J4 modified, J7 moved. Model
 * coordinates equal the mockup's pixels, so the overlay's render is checked where the mockup draws
 * each kind. Exports are compared with the golden files in tests/gui/data/scenario_changes; the
 * renders, exports and captures stay in tests/output/scenario_change_views for review.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/changesetmodel.h"
#include "history/scenarioservice.h"
#include "map/scenariochangesoverlay.h"
#include "ui/panels/changedetailspanel.h"
#include "ui/panels/scenariochangespanel.h"
#include "ui/panels/scenariocomparebar.h"
#include "ui/theme/thememanager.h"
#include "ui/theme/themetokens.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableView>
#include <QTableWidget>
#include <QToolButton>
#include <QtTest>

using namespace openswmmvis::history;
using openswmmvis::ui::ChangeDetailsPanel;
using openswmmvis::ui::ScenarioChangesPanel;
using openswmmvis::ui::ScenarioCompareBar;
using openswmmvis::ui::ThemeManager;

namespace
{

const QString kOutput = QStringLiteral(SCENARIO_VIEWS_OUTPUT);
const QString kGolden = QStringLiteral(SCENARIO_VIEWS_GOLDEN);

Change change(const QString &kind, const QString &id, const QString &what,
              const QString &table = {}, const QString &column = {}, const QString &oldValue = {},
              const QString &newValue = {})
{
    Change c;
    c.objectKind = kind;
    c.objectId = id;
    c.change = what;
    c.table = table;
    c.column = column;
    c.oldValue = oldValue;
    c.newValue = newValue;
    return c;
}

QVector<Change> screenChanges()
{
    QVector<Change> out;
    Change c12 = change(QStringLiteral("link"), QStringLiteral("C12"), QStringLiteral("added"));
    c12.hasExtent = true;
    c12.extent = QRectF(330, 180, 60, 82);
    Change c3 = change(QStringLiteral("link"), QStringLiteral("C3"), QStringLiteral("removed"));
    c3.hasExtent = true;
    c3.extent = QRectF(320, 175, 10, 87);
    Change d6 = change(QStringLiteral("link"), QStringLiteral("C6"), QStringLiteral("modified"),
                       QStringLiteral("links"), QStringLiteral("xsect_geom1"),
                       QStringLiteral("2.5"), QStringLiteral("3.0"));
    d6.displayUnits = true;
    Change r6 = change(QStringLiteral("link"), QStringLiteral("C6"), QStringLiteral("modified"),
                       QStringLiteral("conduits"), QStringLiteral("roughness"),
                       QStringLiteral("0.013"), QStringLiteral("0.012"));
    Change j4 = change(QStringLiteral("node"), QStringLiteral("J4"), QStringLiteral("modified"),
                       QStringLiteral("nodes"), QStringLiteral("invert_elev"),
                       QStringLiteral("4969.0"), QStringLiteral("4968.5"));
    Change j7 = change(QStringLiteral("node"), QStringLiteral("J7"), QStringLiteral("moved"),
                       QStringLiteral("nodes"), QStringLiteral("geom"));
    j7.hasExtent = true;
    j7.extent = QRectF(540, 230, 20, 22);
    out << c12 << c3 << d6 << r6 << j4 << j7;
    return out;
}

const char *kPatch = "SWMMPATCH 1\n"
                     "title:     Changes from R5 to the working copy\n"
                     "\n"
                     "@ link C12 add\n"
                     "  links       link_type=CONDUIT from_node=J9 to_node=J4 xsect_shape=CIRCULAR "
                     "xsect_geom1=1.5\n"
                     "  geom        LINESTRING (330 262, 390 180)\n"
                     "# Drawn on the map to reroute J9 into J4\n"
                     "\n"
                     "@ link C3 remove\n"
                     "  links       link_type=CONDUIT from_node=J9 to_node=J3 xsect_shape=CIRCULAR "
                     "xsect_geom1=1.25\n"
                     "  geom        LINESTRING (330 262, 320 175)\n"
                     "  conduits    roughness=0.013 length=142.0\n"
                     "# Deleted after C12 took over the J9 flow\n"
                     "\n"
                     "@ link C6 modify\n"
                     "  links.xsect_geom1    2.5 -> 3.0\n"
                     "  conduits.roughness   0.013 -> 0.012\n"
                     "# Bulk edit: upsize C6 to 36 in and reline\n"
                     "\n"
                     "@ node J4 modify\n"
                     "  nodes.invert_elev    4969.0 -> 4968.5\n"
                     "\n"
                     "@ node J7 move\n"
                     "  nodes.geom           POINT (540 252) -> POINT (560 230)\n"
                     "# Dragged on the map to match the surveyed manhole\n";

/// The working copy as the mockup draws it.
ObjectDescriber describer()
{
    static const QHash<QString, QPointF> nodes = {
        {QStringLiteral("J3"), {320, 175}}, {QStringLiteral("J4"), {390, 180}},
        {QStringLiteral("J5"), {450, 175}}, {QStringLiteral("J6"), {520, 170}},
        {QStringLiteral("J7"), {560, 230}}, {QStringLiteral("J9"), {330, 262}},
    };
    static const QHash<QString, std::pair<QString, QString>> links = {
        {QStringLiteral("C12"), {QStringLiteral("J9"), QStringLiteral("J4")}},
        {QStringLiteral("C6"), {QStringLiteral("J5"), QStringLiteral("J6")}},
    };
    ObjectDescriber d;
    d.typeName = [](const QString &kind, const QString &id) -> QString {
        if (kind == QLatin1String("node") && nodes.contains(id))
            return QStringLiteral("Junction");
        if (kind == QLatin1String("link") && links.contains(id))
            return QStringLiteral("Conduit");
        return {};
    };
    d.summary = [](const QString &kind, const QString &id) -> QString {
        if (kind == QLatin1String("link") && id == QLatin1String("C12"))
            return QStringLiteral("J9 to J4, 1.5 ft circular");
        return {};
    };
    d.position = [](const QString &kind, const QString &id) -> std::optional<QPointF> {
        if (kind == QLatin1String("node") && nodes.contains(id))
            return nodes.value(id);
        return std::nullopt;
    };
    d.linkShape = [](const QString &) { return QStringLiteral("CIRCULAR"); };
    d.geometry = [](const QString &kind, const QString &id) -> QPolygonF {
        if (kind == QLatin1String("node") && nodes.contains(id))
            return QPolygonF({nodes.value(id)});
        if (kind == QLatin1String("link") && links.contains(id))
            return QPolygonF(
                {nodes.value(links.value(id).first), nodes.value(links.value(id).second)});
        return {};
    };
    return d;
}

void fill(ChangeSetModel *model)
{
    model->setDescriber(describer());
    model->setFlowUnits(0);
    model->setMapUnits(QStringLiteral("ft"));
    model->setChanges(screenChanges(), QStringLiteral("R5 (base)"), QStringLiteral("Working copy"),
                      QString::fromUtf8(kPatch));
}

QString readText(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

/// Pixel coordinates equal model coordinates: scene is (x, −y), so the canvas maps it back.
QPointF toPixel(const QPointF &scene)
{
    return QPointF(scene.x(), -scene.y());
}

QImage render(const ScenarioChangesOverlay &overlay)
{
    QImage image(760, 420, QImage::Format_ARGB32_Premultiplied);
    image.fill(ThemeManager::instance()->colors().surfaceRaised);
    QPainter p(&image);
    overlay.paintOverlay(p, toPixel);
    p.end();
    return image;
}

bool near(const QColor &a, const QColor &b, int tolerance = 40)
{
    return std::abs(a.red() - b.red()) <= tolerance &&
           std::abs(a.green() - b.green()) <= tolerance &&
           std::abs(a.blue() - b.blue()) <= tolerance;
}

/// How many of @p samples points along a to b are near @p color.
int hits(const QImage &image, QPointF a, QPointF b, const QColor &color, int samples = 40,
         int tolerance = 40)
{
    int n = 0;
    for (int i = 0; i < samples; ++i) {
        const QPointF at = a + (b - a) * (double(i) / (samples - 1));
        n += near(image.pixelColor(at.toPoint()), color, tolerance) ? 1 : 0;
    }
    return n;
}

/// The halo at 50 % over the surface.
QColor blended(const QColor &top, const QColor &under, double alpha)
{
    return QColor::fromRgbF(float(top.redF() * alpha + under.redF() * (1 - alpha)),
                            float(top.greenF() * alpha + under.greenF() * (1 - alpha)),
                            float(top.blueF() * alpha + under.blueF() * (1 - alpha)));
}

} // namespace

class TestScenarioChangeViews : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void tableShowsTheCompare();
    void exportsMatchTheGoldenFiles();
    void overlayDrawsEachKind();
    void chipsHideOnlyTheirKind();
    void detailsFollowTheSelection();
    void compareBarWrapsWhenNarrow();
    void accessibilityAndCaptures();
};

void TestScenarioChangeViews::initTestCase()
{
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
    QVERIFY(QDir().mkpath(kOutput));
}

void TestScenarioChangeViews::tableShowsTheCompare()
{
    ChangeSetModel model;
    fill(&model);
    ScenarioChangesPanel panel;
    panel.setModel(&model);
    panel.resize(1000, 300);
    QCOMPARE(panel.rowCountLabel()->text(), QStringLiteral("6 rows"));
    QCOMPARE(panel.view()->model()->headerData(ChangeSetModel::BaseColumn, Qt::Horizontal),
             QVariant(QStringLiteral("R5 (base)")));
    // Screen 01's rows: the removed conduit is described from the patch.
    QCOMPARE(model.index(0, ChangeSetModel::TargetColumn).data().toString(),
             QStringLiteral("J9 to J4, 1.5 ft circular"));
    QCOMPARE(model.index(1, ChangeSetModel::BaseColumn).data().toString(),
             QStringLiteral("J9 to J3, 1.25 ft circular"));
    QCOMPARE(model.index(1, ChangeSetModel::KindColumn).data().toString(),
             QStringLiteral("Conduit"));
    QCOMPARE(model.index(2, ChangeSetModel::FieldColumn).data().toString(),
             QStringLiteral("Diameter"));

    // A row click selects its object everywhere; every row of the object shows it.
    QSignalSpy activated(&panel, &ScenarioChangesPanel::objectActivated);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QRect cell = panel.view()->visualRect(model.index(3, ChangeSetModel::FieldColumn));
    QTest::mouseClick(panel.view()->viewport(), Qt::LeftButton, {}, cell.center());
    QCOMPARE(activated.count(), 1);
    QCOMPARE(model.selectedId(), QStringLiteral("C6"));
    QVERIFY(model.index(2, 0).data(ChangeSetModel::SelectedRole).toBool());
    QVERIFY(model.index(3, 0).data(ChangeSetModel::SelectedRole).toBool());
    QVERIFY(!model.index(4, 0).data(ChangeSetModel::SelectedRole).toBool());

    // Filters reach the count.
    model.setKindVisible(ChangeKind::Modified, false);
    QCOMPARE(panel.rowCountLabel()->text(), QStringLiteral("3 rows"));
    model.setChanges({}, {}, {});
    QCOMPARE(panel.rowCountLabel()->text(), QStringLiteral("0 rows"));
    QVERIFY(!panel.exportCsvButton()->isEnabled());
}

void TestScenarioChangeViews::exportsMatchTheGoldenFiles()
{
    ChangeSetModel model;
    fill(&model);
    const QString csv = kOutput + QStringLiteral("/changes.csv");
    const QString md = kOutput + QStringLiteral("/changes.md");
    QString error;
    QVERIFY2(ScenarioChangesPanel::exportTo(model, csv, false, &error), qPrintable(error));
    QVERIFY2(ScenarioChangesPanel::exportTo(model, md, true, &error), qPrintable(error));
    QCOMPARE(readText(csv), readText(kGolden + QStringLiteral("/changes.csv")));
    QCOMPARE(readText(md), readText(kGolden + QStringLiteral("/changes.md")));
    QVERIFY(!readText(csv).isEmpty());
    // A file that cannot be written says why.
    QVERIFY(!ScenarioChangesPanel::exportTo(model, kOutput + QStringLiteral("/missing/x.csv"),
                                            false, &error));
    QVERIFY(!error.isEmpty());
}

void TestScenarioChangeViews::overlayDrawsEachKind()
{
    const auto &c = ThemeManager::instance()->colors();
    ChangeSetModel model;
    fill(&model);
    ScenarioChangesOverlay overlay(&model);
    overlay.setViewSize([] { return QSizeF(760, 420); });
    QCOMPARE(overlay.shapes().size(), 5); // one per object

    QImage image = render(overlay);
    QVERIFY(image.save(kOutput + QStringLiteral("/overlay-light.png")));
    const QColor halo = blended(c.changeModifiedHalo, c.surfaceRaised, 0.5);
    // Added: a solid line from J9 to J4 (badge and label sit at its middle).
    QVERIFY(hits(image, {335, 255}, {350, 234}, c.changeAdded) >= 35);
    // Removed: a dashed ghost from J9 to J3 — some of it drawn, some of it gaps.
    const int removed = hits(image, {328, 245}, {322, 195}, c.changeRemoved);
    QVERIFY2(removed >= 10 && removed <= 32, qPrintable(QString::number(removed)));
    // Modified: the halo along C6 and the ring around J4.
    QVERIFY(hits(image, {458, 174}, {472, 173}, halo, 20) >= 15);
    QVERIFY(near(image.pixelColor(380, 180), blended(c.changeModifiedHalo, c.surfaceRaised, 0.35)));
    // Moved: a ring at J7's new spot and, with the ghost, a dashed ring at the old one.
    QVERIFY(hits(image, {566, 225}, {566, 235}, c.changeMoved, 10) >= 3);
    int ghost = 0;
    for (int a = 0; a < 360; a += 10)
        ghost += near(image.pixelColor(QPointF(540 + 7 * std::cos(a * M_PI / 180),
                                               252 + 7 * std::sin(a * M_PI / 180))
                                           .toPoint()),
                      c.changeMoved, 60)
                     ? 1
                     : 0;
    QVERIFY2(ghost >= 6, qPrintable(QString::number(ghost)));
    // The legend sits at the bottom left: its Added swatch is there.
    int swatch = 0;
    for (int y = 340; y < 410; ++y)
        for (int x = 14; x < 50; ++x)
            swatch += near(image.pixelColor(x, y), c.changeAdded, 10) ? 1 : 0;
    QVERIFY2(swatch >= 40, qPrintable(QString::number(swatch)));
    // With the map's scale bar in that corner, the legend takes the bottom-right one.
    overlay.setScaleBarAtLeft([] { return true; });
    const QImage right = render(overlay);
    int leftSwatch = 0, rightSwatch = 0;
    for (int y = 340; y < 410; ++y) {
        for (int x = 14; x < 50; ++x)
            leftSwatch += near(right.pixelColor(x, y), c.changeAdded, 10) ? 1 : 0;
        for (int x = 380; x < 750; ++x)
            rightSwatch += near(right.pixelColor(x, y), c.changeAdded, 10) ? 1 : 0;
    }
    QCOMPARE(leftSwatch, 0);
    QVERIFY2(rightSwatch >= 40, qPrintable(QString::number(rightSwatch)));
    overlay.setScaleBarAtLeft({});

    overlay.setGhostVisible(false);
    const QImage noGhost = render(overlay);
    int left = 0;
    for (int a = 0; a < 360; a += 10)
        left += near(noGhost.pixelColor(QPointF(540 + 7 * std::cos(a * M_PI / 180),
                                                252 + 7 * std::sin(a * M_PI / 180))
                                            .toPoint()),
                     c.changeMoved, 60)
                    ? 1
                    : 0;
    QCOMPARE(left, 0);
    overlay.setGhostVisible(true);

    // The selected object gets the accent's dashed ring: C6 has lines 9 px either side.
    model.setSelectedObject(QStringLiteral("link"), QStringLiteral("C6"));
    overlay.rebuild();
    image = render(overlay);
    QVERIFY(hits(image, {455, 165}, {515, 160}, c.accent) >= 8);
    QVERIFY(image.save(kOutput + QStringLiteral("/overlay-selected-light.png")));

    // Hiding nothing on the map draws nothing.
    overlay.setVisible(false);
    QCOMPARE(hits(render(overlay), {335, 255}, {350, 234}, c.changeAdded), 0);
}

void TestScenarioChangeViews::chipsHideOnlyTheirKind()
{
    const auto &c = ThemeManager::instance()->colors();
    ScenarioService service; // no project: the views read its model alone
    fill(service.changes());
    ScenarioCompareBar bar;
    bar.setService(&service);
    ScenarioChangesPanel table;
    table.setModel(service.changes());
    bar.overlay()->setViewSize([] { return QSizeF(760, 420); });
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));
    QVERIFY(bar.overlay()->isVisible());
    QCOMPARE(bar.chip(ChangeKind::Modified)->text(), QStringLiteral("Modified  2"));
    QCOMPARE(bar.chip(ChangeKind::Removed)->text(), QStringLiteral("Removed  1"));

    QSignalSpy repaint(&bar, &ScenarioCompareBar::overlayChanged);
    bar.chip(ChangeKind::Removed)->click();
    QVERIFY(!bar.chip(ChangeKind::Removed)->isChecked());
    QVERIFY(repaint.count() >= 1);
    // The table drops the removed row only; the counts stay.
    QCOMPARE(table.rowCountLabel()->text(), QStringLiteral("5 rows"));
    QCOMPARE(bar.chip(ChangeKind::Removed)->text(), QStringLiteral("Removed  1"));
    // The overlay drops the removed ghost only.
    QCOMPARE(bar.overlay()->shapes().size(), 4);
    const QImage image = render(*bar.overlay());
    QVERIFY(image.save(kOutput + QStringLiteral("/overlay-no-removed-light.png")));
    QCOMPARE(hits(image, {328, 245}, {322, 195}, c.changeRemoved), 0);
    QVERIFY(hits(image, {335, 255}, {350, 234}, c.changeAdded) >= 35);
    QVERIFY(hits(image, {458, 174}, {472, 173}, blended(c.changeModifiedHalo, c.surfaceRaised, 0.5),
                 20) >= 15);

    bar.chip(ChangeKind::Removed)->click();
    QCOMPARE(table.rowCountLabel()->text(), QStringLiteral("6 rows"));
    QCOMPARE(bar.overlay()->shapes().size(), 5);

    // The ghost box drives the overlay; hiding the bar hides the overlay.
    bar.ghostCheck()->click();
    QVERIFY(!bar.overlay()->ghostVisible());
    bar.hide();
    QVERIFY(!bar.overlay()->isVisible());
    // Without history the compare choices are off.
    QCOMPARE(bar.targetCombo()->count(), 1);
    QVERIFY(!bar.baseCombo()->isEnabled());
}

void TestScenarioChangeViews::detailsFollowTheSelection()
{
    ScenarioService service;
    fill(service.changes());
    ChangeSetModel *model = service.changes();
    ChangeDetailsPanel details;
    details.setService(&service);
    ScenarioChangesPanel table;
    table.setModel(model);
    details.resize(320, 520);
    details.show();
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&details));
    QVERIFY(QTest::qWaitForWindowExposed(&table));
    QVERIFY(!details.titleLabel()->isVisible()); // nothing selected yet

    // From the map (or any view) through the model.
    model->setSelectedObject(QStringLiteral("link"), QStringLiteral("C6"));
    QCOMPARE(details.titleLabel()->text(), QStringLiteral("C6"));
    QCOMPARE(details.kindLabel()->text(), QStringLiteral("Conduit"));
    QCOMPARE(details.chipLabel()->text(), QStringLiteral("Modified"));
    QTableWidget *fields = details.fieldTable();
    QCOMPARE(fields->rowCount(), 2);
    QCOMPARE(fields->horizontalHeaderItem(1)->text(), QStringLiteral("R5 (base)"));
    QCOMPARE(fields->item(0, 0)->text(), QStringLiteral("Diameter (ft)"));
    QCOMPARE(fields->item(0, 1)->text(), QStringLiteral("2.5"));
    QVERIFY(fields->item(0, 1)->font().strikeOut());
    QCOMPARE(fields->item(0, 2)->text(), QStringLiteral("3.0")); // sizes keep display units
    QCOMPARE(details.reasonLabel()->text(),
             QStringLiteral("Bulk edit: upsize C6 to 36 in and reline"));
    QCOMPARE(details.reasonByLabel()->text(), QStringLiteral("Journal · not committed yet"));
    QVERIFY(!details.revertButton()->isEnabled()); // no project behind the service

    // From the table.
    const QRect cell = table.view()->visualRect(model->index(5, ChangeSetModel::ObjectColumn));
    QTest::mouseClick(table.view()->viewport(), Qt::LeftButton, {}, cell.center());
    QCOMPARE(details.titleLabel()->text(), QStringLiteral("J7"));
    QCOMPARE(details.chipLabel()->text(), QStringLiteral("Moved"));
    QCOMPARE(fields->rowCount(), 2);
    QCOMPARE(fields->item(0, 0)->text(), QStringLiteral("X (ft)"));
    QCOMPARE(fields->item(0, 1)->text(), QStringLiteral("540.0"));
    QCOMPARE(fields->item(0, 2)->text(), QStringLiteral("560.0"));
    QCOMPARE(fields->item(1, 0)->text(), QStringLiteral("Y (ft)"));
    QSignalSpy zoom(&details, &ChangeDetailsPanel::zoomRequested);
    details.zoomButton()->click();
    QCOMPARE(zoom.count(), 1);
    QCOMPARE(zoom.first().first().toRectF(), QRectF(540, 230, 20, 22));

    // A removed object: its base side from the patch, and nothing struck that was not there.
    model->setSelectedObject(QStringLiteral("link"), QStringLiteral("C3"));
    QCOMPARE(details.chipLabel()->text(), QStringLiteral("Removed"));
    QCOMPARE(fields->item(0, 1)->text(), QStringLiteral("J9 to J3, 1.25 ft circular"));
    QCOMPARE(fields->item(0, 2)->text(), QStringLiteral("—"));
    QCOMPARE(details.reasonLabel()->text(),
             QStringLiteral("Deleted after C12 took over the J9 flow"));
    // An added object is new in the working copy.
    model->setSelectedObject(QStringLiteral("link"), QStringLiteral("C12"));
    QVERIFY(!fields->item(0, 1)->font().strikeOut());
    QCOMPARE(details.historyLabel()->text(), QStringLiteral("New in the working copy"));

    // A selection without changes empties the panel.
    model->setSelectedObject(QStringLiteral("node"), QStringLiteral("J1"));
    QVERIFY(!details.titleLabel()->isVisible());
}

void TestScenarioChangeViews::compareBarWrapsWhenNarrow()
{
    ScenarioService service;
    fill(service.changes());
    // Over the top of the map, as the project window places it when the map resizes.
    QWidget host;
    auto *bar = new ScenarioCompareBar(&host);
    bar->setService(&service);
    const auto place = [&host, bar](int width) {
        host.resize(width, 300);
        bar->setGeometry(0, 0, width, bar->sizeHint().height());
    };
    place(1600);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QList<QWidget *> controls = {bar->targetCombo(), bar->baseCombo()};
    for (int k = 0; k < kChangeKindCount; ++k)
        controls << bar->chip(ChangeKind(k));
    controls << bar->ghostCheck() << bar->closeButton();
    const auto rect = [bar](QWidget *w) { return QRect(w->mapTo(bar, QPoint()), w->size()); };
    // Down to about 610 px: the second row holds the chips and the ghost box, and no third one.
    for (const int width : {1600, 900, 640}) {
        place(width);
        QCOMPARE(bar->width(), width);
        QStringList sizes;
        for (QWidget *w : controls)
            sizes << QStringLiteral("%1 %2/%3 at %4,%5 h%6")
                         .arg(w->objectName())
                         .arg(w->width())
                         .arg(w->sizeHint().width())
                         .arg(rect(w).x())
                         .arg(rect(w).y())
                         .arg(w->height());
        qInfo().noquote() << width << "x" << bar->height() << ":"
                          << sizes.join(QStringLiteral(", "));
        // Every control whole, inside the bar and clear of the others.
        for (int i = 0; i < controls.size(); ++i) {
            QWidget *w = controls[i];
            QVERIFY2(w->isVisible() && bar->rect().contains(rect(w)), qPrintable(w->objectName()));
            QVERIFY2(w->width() >= w->sizeHint().width(), qPrintable(w->objectName()));
            for (int j = i + 1; j < controls.size(); ++j)
                QVERIFY2(
                    !rect(w).intersects(rect(controls[j])),
                    qPrintable(w->objectName() + QLatin1Char(' ') + controls[j]->objectName()));
        }
        // Tab goes target, base, the chips, the ghost box, close, whichever row each is on.
        QWidget *at = bar->targetCombo();
        for (int i = 1; i < controls.size(); ++i) {
            for (int step = 0; step < 100 && (at == controls[i - 1] || !controls.contains(at));
                 ++step)
                at = at->nextInFocusChain();
            QCOMPARE(at, controls[i]);
        }
    }
    // Wide, one row; narrower, the ghost box and then the chips go to a second row.
    const auto row = [&rect](QWidget *w) { return rect(w).center().y(); };
    place(1600);
    QCOMPARE(row(bar->ghostCheck()), row(bar->targetCombo()));
    QCOMPARE(row(bar->chip(ChangeKind::Moved)), row(bar->targetCombo()));
    place(900);
    QCOMPARE(row(bar->chip(ChangeKind::Moved)), row(bar->targetCombo()));
    QVERIFY(row(bar->ghostCheck()) > row(bar->targetCombo()));
    place(640);
    QVERIFY(row(bar->chip(ChangeKind::Added)) > row(bar->targetCombo()));
    QCOMPARE(row(bar->ghostCheck()), row(bar->chip(ChangeKind::Added)));
}

void TestScenarioChangeViews::accessibilityAndCaptures()
{
    for (const auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
        ThemeManager::instance()->setMode(mode);
        const QString suffix =
            mode == ThemeManager::Mode::Light ? QStringLiteral("light") : QStringLiteral("dark");
        ScenarioService service;
        fill(service.changes());
        service.changes()->setSelectedObject(QStringLiteral("link"), QStringLiteral("C6"));
        ScenarioCompareBar bar;
        bar.setService(&service);
        bar.resize(1000, 44);
        ScenarioChangesPanel table;
        table.setModel(service.changes());
        table.resize(1000, 290);
        ChangeDetailsPanel details;
        details.setService(&service);
        details.resize(320, 520);
        for (QWidget *w : {static_cast<QWidget *>(&bar), static_cast<QWidget *>(&table),
                           static_cast<QWidget *>(&details)}) {
            w->show();
            QVERIFY(QTest::qWaitForWindowExposed(w));
        }
        QVERIFY(bar.grab().save(kOutput + QStringLiteral("/compare-bar-%1.png").arg(suffix)));
        QVERIFY(table.grab().save(kOutput + QStringLiteral("/changes-table-%1.png").arg(suffix)));
        QVERIFY(
            details.grab().save(kOutput + QStringLiteral("/change-details-%1.png").arg(suffix)));
        ScenarioChangesOverlay overlay(service.changes());
        overlay.setViewSize([] { return QSizeF(760, 420); });
        QVERIFY(render(overlay).save(kOutput + QStringLiteral("/overlay-%1.png").arg(suffix)));

        // Names for assistive technology; keyboard reach.
        QVERIFY(!table.view()->accessibleName().isEmpty());
        QVERIFY(!details.fieldTable()->accessibleName().isEmpty());
        QVERIFY(!bar.targetCombo()->accessibleName().isEmpty());
        QVERIFY(!bar.baseCombo()->accessibleName().isEmpty());
        for (int k = 0; k < kChangeKindCount; ++k)
            QVERIFY(bar.chip(ChangeKind(k))->accessibleName().contains(QStringLiteral("shown")));
        QVERIFY(!bar.closeButton()->accessibleName().isEmpty());
        QVERIFY(details.zoomButton()->focusPolicy() & Qt::TabFocus);
    }
    ThemeManager::instance()->setMode(ThemeManager::Mode::Light);
}

QTEST_MAIN(TestScenarioChangeViews)
#include "test_scenario_change_views.moc"
