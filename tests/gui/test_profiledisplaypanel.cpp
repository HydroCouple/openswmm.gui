/**
 * @file      test_profiledisplaypanel.cpp
 * @brief     The profile Display panel: rows open in place, find, looks, Reset (P3).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include <QtTest>
#include <QAbstractButton>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSignalSpy>
#include <QSlider>
#include <QToolButton>

#include "plot/groundwatersectionstyle.h"
#include "plot/meshprofileplotoptions.h"
#include "plot/profiledisplayrows.h"
#include "plot/profileelementmodel.h"
#include "ui/widgets/profiledisplaypanel.h"

#include <QScrollArea>
#include <QScrollBar>

using ProfileSection::SeriesDefinition;
using ProfileSection::SeriesRole;

namespace
{
QString outputDir()
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .absoluteFilePath(QStringLiteral("../../output/profile_p3_display_2026-12-22/panel"));
}

struct Fixture {
    MeshProfilePlotOptions options;
    GroundwaterSectionStyle groundwater;
    QVector<SeriesDefinition> series;
    bool marker = true;
    ProfileElementModel model;
    ProfileDisplayPanel panel;

    Fixture()
    {
        SeriesDefinition velocity;
        velocity.id = "s2";
        velocity.label = "Velocity";
        velocity.role = SeriesRole::Scalar;
        series = {velocity};
        ProfileDisplayRows::MeshSectionAccess access;
        access.options = &options;
        access.groundwater = &groundwater;
        access.series = [this] { return series; };
        access.setSeries = [this](const QVector<SeriesDefinition> &s) {
            series = s;
            model.refresh();
        };
        access.markerShown = [this] { return marker; };
        access.setMarkerShown = [this](bool on) {
            marker = on;
            model.refresh();
        };
        model.setElements(ProfileDisplayRows::meshSection(access));
        model.watch(&options, &MeshProfilePlotOptions::changed);
        model.watch(&groundwater, &GroundwaterSectionStyle::changed);
        panel.setModel(&model);
        QVector<ProfileDisplayPanel::Look> looks;
        for (const QString &name : ProfileDisplayRows::meshSectionLooks())
            looks.append({name, ProfileDisplayRows::meshSectionLook(name)});
        panel.setLooks(QStringLiteral("section"), looks, ProfileDisplayRows::meshSectionDefaults());
        panel.resize(300, 700);
        panel.show();
    }

    QWidget *row(const QString &id) { return panel.findChild<QWidget *>("row:" + id); }
    template <typename T> T *in(const QString &id, const QString &name)
    {
        QWidget *r = row(id);
        return r ? r->findChild<T *>(name) : nullptr;
    }
    QAction *lookAction(const QString &name)
    {
        auto *button = panel.findChild<QToolButton *>("lookButton");
        if (!button || !button->menu())
            return nullptr;
        for (QAction *action : button->menu()->actions())
            if (action->objectName() == name)
                return action;
        return nullptr;
    }
};
} // namespace

class TestProfileDisplayPanel : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(QDir().mkpath(outputDir()));
        QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMProfileDisplayPanel"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, outputDir() + "/settings");
        QSettings().clear();
    }

    /** @brief One row per model row, grouped under the model's groups. */
    void rowsAndGroupsMirrorTheModel()
    {
        Fixture f;
        for (const QString &id : f.model.ids())
            QVERIFY2(f.row(id), qPrintable(id));
        for (const QString &group :
             {"Section", "Water", "Groundwater", "Scalars", "Annotations"})
            QVERIFY2(f.panel.findChild<QLabel *>("group:" + QString(group)), qPrintable(QString(group)));
        QCOMPARE(f.in<QLabel>("surface", "name")->text(), QString("Water surface"));
        QCOMPARE(f.in<QLabel>("surface", "note")->text(),
                 QString("%1 px").arg(QLocale().toString(f.options.wseLinePen().widthF())));
        QVERIFY(!f.in<QToolButton>("ground", "eye")); // the ground line is always drawn
        QVERIFY(f.in<QToolButton>("surface", "eye"));
        // Rows open one at a time, by click or by selectElement().
        QVERIFY(!f.in<QWidget>("surface", "editor")->isVisible());
        QTest::mouseClick(f.in<QWidget>("surface", "header"), Qt::LeftButton);
        QVERIFY(f.in<QWidget>("surface", "editor")->isVisible());
        QCOMPARE(f.panel.selectedElement(), QString("surface"));
        f.panel.selectElement("depth");
        QVERIFY(f.in<QWidget>("depth", "editor")->isVisible());
        QVERIFY(!f.in<QWidget>("surface", "editor")->isVisible());
        QTest::mouseClick(f.in<QWidget>("depth", "header"), Qt::LeftButton);
        QVERIFY(!f.in<QWidget>("depth", "editor")->isVisible());
        QVERIFY(f.panel.selectedElement().isEmpty());
        // A row's editor shows only its own settings.
        f.panel.selectElement("surface");
        QVERIFY(f.in<QAbstractButton>("surface", "width:2.5"));
        QVERIFY(f.in<QAbstractButton>("surface", "pattern:dotted"));
        QVERIFY(!f.in<QSlider>("surface", "opacity"));
        f.panel.selectElement("depth");
        QVERIFY(f.in<QSlider>("depth", "opacity"));
        QVERIFY(!f.in<QAbstractButton>("depth", "width:2.5"));
        f.panel.selectElement("table");
        QVERIFY(f.in<QAbstractButton>("table", "pattern:dashed"));
        QVERIFY(!f.in<QAbstractButton>("table", "pattern:dotted"));
        f.panel.selectElement("legend");
        QVERIFY(!f.in<QWidget>("legend", "editor") ||
                !f.in<QWidget>("legend", "editor")->isVisible());
    }

    /** @brief Swatches, eye, width and pattern write the options through the model. */
    void editorsWriteTheModel()
    {
        Fixture f;
        f.panel.selectElement("surface");
        QTest::mouseClick(f.in<QAbstractButton>("surface", "color:#0e7c66"), Qt::LeftButton);
        QCOMPARE(f.options.wseLinePen().color(), QColor("#0e7c66"));
        QTest::mouseClick(f.in<QAbstractButton>("surface", "width:4"), Qt::LeftButton);
        QCOMPARE(f.options.wseLinePen().widthF(), 4.0);
        QCOMPARE(f.in<QLabel>("surface", "note")->text(), QString("4 px"));
        QVERIFY(f.in<QAbstractButton>("surface", "width:4")->isChecked());
        QTest::mouseClick(f.in<QAbstractButton>("surface", "pattern:dashed"), Qt::LeftButton);
        QCOMPARE(f.options.wseLinePen().style(), Qt::DashLine);
        QVERIFY(f.in<QAbstractButton>("surface", "pattern:dashed")->isChecked());
        QTest::mouseClick(f.in<QToolButton>("surface", "eye"), Qt::LeftButton);
        QVERIFY(!f.options.showWseLine());
        QVERIFY(!f.in<QToolButton>("surface", "eye")->isChecked());

        f.panel.selectElement("depth");
        f.in<QSlider>("depth", "opacity")->setValue(25);
        QCOMPARE(f.options.depthFillBrush().color().alpha(), qRound(0.25 * 255));

        // A change made elsewhere shows in the row.
        QPen pen = f.options.wseLinePen();
        pen.setWidthF(1.5);
        f.options.setWseLinePen(pen);
        QCOMPARE(f.in<QLabel>("surface", "note")->text(), QString("%1 px").arg(QLocale().toString(1.5)));

        // A scalar track: time rule, range and Remove.
        f.panel.selectElement("series:s2");
        QTest::mouseClick(f.in<QAbstractButton>("series:s2", "time:exact"), Qt::LeftButton);
        QCOMPARE(f.series[0].timePolicy, ProfileSection::TimePolicy::Exact);
        auto *autoRange = f.in<QCheckBox>("series:s2", "autoRange");
        QVERIFY(autoRange && autoRange->isChecked());
        QVERIFY(!f.in<QDoubleSpinBox>("series:s2", "rangeMax")->isEnabled());
        autoRange->click();
        QVERIFY(f.series[0].customRange);
        QVERIFY(f.in<QDoubleSpinBox>("series:s2", "rangeMax")->isEnabled());
        f.in<QDoubleSpinBox>("series:s2", "rangeMax")->setValue(3.0);
        QCOMPARE(f.series[0].maximum, 3.0);
        QSignalSpy removed(&f.panel, &ProfileDisplayPanel::removeRequested);
        QTest::mouseClick(f.in<QAbstractButton>("series:s2", "remove"), Qt::LeftButton);
        QCOMPARE(removed.count(), 1);
        QCOMPARE(removed.first().at(0).toString(), QString("series:s2"));

        // The shading's extra settings go to the owner (the groundwater popup).
        f.panel.selectElement("shade");
        QSignalSpy more(&f.panel, &ProfileDisplayPanel::moreRequested);
        QTest::mouseClick(f.in<QAbstractButton>("shade", "more"), Qt::LeftButton);
        QCOMPARE(more.count(), 1);
        QCOMPARE(more.first().at(0).toString(), QString("shade"));
        QVERIFY(more.first().at(1).value<QWidget *>());
    }

    /** @brief Find keeps the rows whose name matches, and their group labels. */
    void findFiltersRows()
    {
        Fixture f;
        auto *find = f.panel.findChild<QLineEdit *>("findRows");
        QVERIFY(find);
        QTest::keyClicks(find, "water");
        QVERIFY(f.row("surface")->isVisible());
        QVERIFY(f.row("table")->isVisible());
        QVERIFY(!f.row("ground")->isVisible());
        QVERIFY(!f.row("legend")->isVisible());
        QVERIFY(!f.panel.findChild<QLabel *>("group:Section")->isVisible());
        QVERIFY(f.panel.findChild<QLabel *>("group:Water")->isVisible());
        find->clear();
        QVERIFY(f.row("ground")->isVisible());
        QVERIFY(f.panel.findChild<QLabel *>("group:Section")->isVisible());
    }

    /** @brief Built-in and saved looks restyle; Reset restores the style and what is shown. */
    void looksSaveApplyAndReset()
    {
        Fixture f;
        QVERIFY(f.lookAction("look:Standard"));
        QVERIFY(f.lookAction("look:Print"));
        QVERIFY(f.lookAction("saveLook"));
        f.lookAction("look:Presentation")->trigger();
        QCOMPARE(f.options.wseLinePen().color(), QColor("#0b4f8a"));

        QVERIFY(f.model.setValue("surface", QColor("#d9580d"), ProfileElementModel::ColorRole));
        QVERIFY(f.panel.saveCurrentLook("Orange water"));
        QVERIFY(ProfileDisplayPanel::savedLookNames("section").contains("Orange water"));
        QVERIFY(!ProfileDisplayPanel::savedLookNames("network").contains("Orange water"));
        QVERIFY(f.lookAction("look:Orange water")); // offered at once
        f.lookAction("look:Standard")->trigger();
        QCOMPARE(f.model.styleOf(), ProfileDisplayRows::meshSectionLook("Standard"));
        QVERIFY(f.panel.applyLook("Orange water"));
        QCOMPARE(f.options.wseLinePen().color(), QColor("#d9580d"));
        QVERIFY(!f.panel.applyLook("No such look"));

        // Another panel of the same kind offers it too.
        Fixture second;
        QVERIFY(second.lookAction("look:Orange water"));

        QVERIFY(f.model.setValue("depth", false, ProfileElementModel::VisibleRole));
        QTest::mouseClick(f.panel.findChild<QAbstractButton *>("resetLook"), Qt::LeftButton);
        QCOMPARE(f.model.styleOf(true), ProfileDisplayRows::meshSectionDefaults());
        QVERIFY(f.options.showDepthFill());
    }

    /** @brief Pictures for review: the panel closed, a line row open and a scalar row open. */
    void rendersForReview()
    {
        Fixture f;
        f.panel.resize(300, 760);
        f.panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&f.panel));
        const auto settle = [] { QTest::qWait(50); }; // opening a row lays the rows out again
        settle();
        QVERIFY(f.panel.grab().save(outputDir() + "/panel-rows.png"));
        f.panel.selectElement("surface");
        settle();
        QVERIFY(f.panel.grab().save(outputDir() + "/panel-water-surface-open.png"));
        f.panel.selectElement("series:s2");
        settle();
        QVERIFY(f.panel.grab().save(outputDir() + "/panel-scalar-open.png"));
    }

    /** @brief At the panel's narrowest, every row fits open: the list never runs past the
     *  panel's edge (a long name elides, the editors are sized for it). */
    void openRowsFitTheNarrowestPanel()
    {
        Fixture f;
        f.panel.resize(f.panel.minimumSizeHint().width(), 760);
        f.panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&f.panel));
        auto *scroll = f.panel.findChild<QScrollArea *>("displayRowsScroll");
        QVERIFY(scroll);
        for (const QString &id : f.model.ids()) {
            f.panel.selectElement(id);
            QTest::qWait(20); // opening a row lays the rows out again
            QVERIFY2(scroll->widget()->width() <= scroll->viewport()->width(),
                     qPrintable(QString("%1: rows %2 px in a %3 px list")
                                    .arg(id)
                                    .arg(scroll->widget()->width())
                                    .arg(scroll->viewport()->width())));
            QCOMPARE(scroll->horizontalScrollBar()->value(), 0);
        }
    }

    /** @brief Rows rebuild when the model's rows change; the open row stays open. */
    void rebuildKeepsTheOpenRow()
    {
        Fixture f;
        f.panel.selectElement("surface");
        ProfileDisplayRows::MeshSectionAccess access;
        access.options = &f.options;
        access.groundwater = &f.groundwater;
        f.model.setElements(ProfileDisplayRows::meshSection(access));
        QVERIFY(!f.row("series:s2"));
        QVERIFY(f.row("surface"));
        QCOMPARE(f.panel.selectedElement(), QString("surface"));
        QVERIFY(f.in<QWidget>("surface", "editor")->isVisible());
    }
};

QTEST_MAIN(TestProfileDisplayPanel)
#include "test_profiledisplaypanel.moc"
