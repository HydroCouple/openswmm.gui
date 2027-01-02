/*! \file test_figurecapture_dockselect.cpp
 *  \brief The manual-figure driver can select objects before the command that fills a dock.
 *
 *  Profiles open as a tab in a dock, so a profile figure is a widget row whose
 *  action (Plot Profile) needs the selection first. "hostSelectFirst" selects
 *  before that action. Without it a widget row keeps selecting after its action
 *  and page, which the Attribute Table and Property Editor rows rely on.
 *  Manifests, figures and run.json go to tests/output/figurecapture_dockselect.
 */
#include "ui/util/figurecapture.h"

#include <QAction>
#include <QDeadlineTimer>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QTimer>
#include <QVBoxLayout>
#include <QtTest>

using openswmmvis::ui::FigureCapture;

namespace
{

/*! A main window with an object list and an empty profile dock. Its Plot
 *  Profile opens a tab in the dock only when J3 and O1 are selected. */
struct Host {
    QMainWindow window;
    QListWidget *list = nullptr;
    QDockWidget *dock = nullptr;
    int plotted = 0;

    Host()
    {
        auto *panel = new QWidget(&window);
        panel->setObjectName(QStringLiteral("ObjectBrowserPanel"));
        auto *panelLayout = new QVBoxLayout(panel);
        list = new QListWidget(panel);
        list->setSelectionMode(QAbstractItemView::ExtendedSelection);
        list->addItems({QStringLiteral("J1"), QStringLiteral("J3"), QStringLiteral("O1")});
        panelLayout->addWidget(list);
        window.setCentralWidget(panel);

        dock = new QDockWidget(QStringLiteral("1D Profiles"), &window);
        dock->setObjectName(QStringLiteral("dockWidgetProfiles1D"));
        auto *tabs = new QWidget(dock);
        new QVBoxLayout(tabs);
        dock->setWidget(tabs);
        window.addDockWidget(Qt::BottomDockWidgetArea, dock);

        auto *plot = new QAction(QStringLiteral("Plot Profile"), &window);
        plot->setObjectName(QStringLiteral("test.plotProfile"));
        QObject::connect(plot, &QAction::triggered, &window, [this, tabs] {
            ++plotted;
            QStringList picked;
            for (const QListWidgetItem *item : list->selectedItems())
                picked << item->text();
            if (!picked.contains(QStringLiteral("J3")) || !picked.contains(QStringLiteral("O1")))
                return; // no route, so no tab
            auto *tab = new QLabel(QStringLiteral("J3 to O1"), tabs);
            tab->setObjectName(QStringLiteral("profileTab"));
            tabs->layout()->addWidget(tab);
        });

        window.resize(800, 600);
        window.show();
    }
};

/*! The profile figure's recipe, as figures.json writes it. */
QJsonObject profileRow(const QString &name, bool selectFirst)
{
    QJsonObject row{{QStringLiteral("name"), name},
                    {QStringLiteral("widget"), QStringLiteral("profileTab")},
                    {QStringLiteral("action"), QStringLiteral("test.plotProfile")},
                    {QStringLiteral("hostSelect"), QStringLiteral("J3")},
                    {QStringLiteral("hostSelectMore"), QJsonArray{QStringLiteral("O1")}},
                    {QStringLiteral("hostSelectIn"), QStringLiteral("ObjectBrowserPanel")},
                    {QStringLiteral("floatDock"), true},
                    {QStringLiteral("size"), QStringLiteral("400x300")}};
    if (selectFirst)
        row.insert(QStringLiteral("hostSelectFirst"), true);
    return row;
}

/*! Run one row through the driver; returns its run.json row. */
QJsonObject capture(Host &host, const QString &caseName, const QJsonObject &row)
{
    const QString dir = QStringLiteral(FIGCAP_TEST_OUTPUT "/") + caseName;
    QDir().mkpath(dir);
    const QJsonObject defaults{{QStringLiteral("startupMs"), 0},
                               {QStringLiteral("settleMs"), 50},
                               {QStringLiteral("watchdogMs"), 5000},
                               {QStringLiteral("outDir"), dir}};
    const QString manifest = dir + QStringLiteral("/manifest.json");
    QFile file(manifest);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return {};
    file.write(QJsonDocument(QJsonObject{{QStringLiteral("defaults"), defaults},
                                         {QStringLiteral("figures"), QJsonArray{row}}})
                   .toJson());
    file.close();

    qputenv("SWMMVIS_CAPTURE_MANIFEST", manifest.toUtf8());
    qunsetenv("SWMMVIS_CAPTURE_ONLY");
    qunsetenv("SWMMVIS_CAPTURE_STARTUP_MS");
    FigureCapture *driver = FigureCapture::createIfRequested(&host.window, &host.window);
    qunsetenv("SWMMVIS_CAPTURE_MANIFEST");
    if (!driver)
        return {};

    // The driver ends its run with qApp->exit(), after which every QEventLoop::exec() in
    // this process returns at once; so pump events until it has written its report.
    QFile report(dir + QStringLiteral("/run.json"));
    report.remove();
    QTimer::singleShot(0, driver, [driver] { driver->start(); });
    QDeadlineTimer deadline(15000);
    while (!report.exists() && !deadline.hasExpired())
        QTest::qWait(20);
    if (!report.open(QIODevice::ReadOnly))
        return {};
    const QJsonArray rows =
        QJsonDocument::fromJson(report.readAll()).object().value(QStringLiteral("figures")).toArray();
    return rows.isEmpty() ? QJsonObject{} : rows.first().toObject();
}

} // namespace

class TestFigureCaptureDockSelect : public QObject
{
    Q_OBJECT

private slots:
    /** @brief With hostSelectFirst the selection is made before Plot Profile, so the tab opens. */
    void selectFirstOpensTheProfileTab()
    {
        Host host;
        const QJsonObject result =
            capture(host, QStringLiteral("select_first"), profileRow("profile.png", true));
        QVERIFY2(result.value(QStringLiteral("status")).toString() == QLatin1String("ok"),
                 qPrintable(result.value(QStringLiteral("detail")).toString()));
        QCOMPARE(host.plotted, 1);
        QVERIFY(host.dock->isFloating());
        QVERIFY(QFile::exists(QStringLiteral(FIGCAP_TEST_OUTPUT "/select_first/profile.png")));
    }

    /** @brief A widget row without it still selects after its action, as the table rows need. */
    void widgetRowsStillSelectAfterTheirAction()
    {
        Host host;
        const QJsonObject result =
            capture(host, QStringLiteral("select_after"), profileRow("profile.png", false));
        QCOMPARE(result.value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
        QVERIFY2(result.value(QStringLiteral("detail")).toString().contains(
                     QStringLiteral("no widget named or classed 'profileTab'")),
                 qPrintable(result.value(QStringLiteral("detail")).toString()));
        QCOMPARE(host.plotted, 1);
        QVERIFY(host.list->selectedItems().isEmpty()); // Plot Profile ran with nothing selected
    }

    /** @brief A checkable preparation action is switched on, never off: a profile tab kept
     *  from an earlier figure may already show its Display panel. */
    void checkablePreparationActionsOnlySwitchOn()
    {
        for (const bool alreadyOn : {false, true}) {
            Host host;
            auto *panel = new QAction(QStringLiteral("Display"), &host.window);
            panel->setObjectName(QStringLiteral("test.showPanel"));
            panel->setCheckable(true);
            panel->setChecked(alreadyOn);
            QJsonObject row = profileRow("profile.png", true);
            row.insert(QStringLiteral("prepareActions"), QJsonArray{QStringLiteral("test.showPanel")});
            const QJsonObject result = capture(
                host, alreadyOn ? QStringLiteral("prepare_on") : QStringLiteral("prepare_off"), row);
            QVERIFY2(result.value(QStringLiteral("status")).toString() == QLatin1String("ok"),
                     qPrintable(result.value(QStringLiteral("detail")).toString()));
            QVERIFY2(panel->isChecked(), alreadyOn ? "an open panel was toggled shut"
                                                   : "a closed panel was not opened");
        }
    }
};

QTEST_MAIN(TestFigureCaptureDockSelect)
#include "test_figurecapture_dockselect.moc"
