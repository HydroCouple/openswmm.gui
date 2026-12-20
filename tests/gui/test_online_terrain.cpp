/**
 * @file      test_online_terrain.cpp
 * @brief     Online terrain as the 3D view's Ground (plan 2026-12-19): who gets it, what is asked
 *            first, how a "no" is taken back, and that nothing is downloaded without a yes.
 * @details   Every case runs in a real project window on scene_network.inp (EPSG:3857), against a
 *            server on this machine (HeightTileServer); the internet is never used. Cases that
 *            promise no download count the server's requests, and each also makes the same window
 *            download once, so that a count of zero means something.
 *
 *            Projects, pictures and settings are written to tests/output/globe3d/online.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "heighttileserver.h"

#include "core/preferencesmanager.h"
#include "layers/gisrasterlayer.h"
#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/spatialreferencesystem.h"
#include "project/openswmmvisworkspace.h"
#include "project/projectserializer.h"
#include "scene/geoframe.h"
#include "scene/globeview.h"
#include "scene/terraindisplaymodel.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/preferencesdialog.h"
#include "ui/toolbars/viewtoolbar.h"
#include "ui/widgets/onlineterrainprompt.h"
#include "ui/widgets/viewcontrolsoverlay.h"
#include "ui/widgets/viewreadout.h"

#include <openswmm/engine/openswmm_nodes.h>

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>

#include <memory>

using namespace openswmmvis::scene;
using openswmmvis::ui::OnlineTerrainPrompt;
using Choice = PreferencesManager::OnlineTerrain;

namespace
{

constexpr int kQuietMs = 400; ///< Long enough for a request to reach a server on this machine.

QString output(const QString &name)
{
    const QString dir = QStringLiteral(SWMMVIS_ONLINE_TEST_OUTPUT);
    QDir().mkpath(dir);
    return QDir(dir).filePath(name);
}

QString fixture(const QString &name)
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."))).filePath(name);
}

/*! \brief A hill, above the model everywhere: the ground differs from the flat plane. */
double hill(double lon, double lat)
{
    return 120.0 + 40.0 * std::sin(lon * 900.0) * std::cos(lat * 900.0);
}

/*! \brief A shown project window with the 3D view, opened as the application opens one. */
struct Window {
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;
    GlobeView *globe = nullptr;
    TerrainDisplayModel *ground = nullptr;

    bool open(const QString &project = {}, int width = 900)
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window =
            new SWMMVisProjectWindow(ws, fixture(QStringLiteral("scene_network.inp")), nullptr);
        QList<QString> warnings, errors;
        if (!window->loadModel(warnings, errors))
            return false;
        window->setMapRenderer(SWMMVisProjectWindow::MapRenderer::Scene3D);
        window->resize(width, 700);
        window->show();
        if (!QTest::qWaitForWindowExposed(window))
            return false;
        QString error;
        if (!project.isEmpty() && !ProjectSerializer::applyFromFile(project, window, &error)) {
            qWarning("%s", qPrintable(error));
            return false;
        }
        globe = window->globeView();
        ground = window->terrainDisplay();
        window->offerOnlineTerrain();
        return globe && globe->frame() && globe->frame()->isGlobe() && ground->onlineAvailable();
    }
    [[nodiscard]] bool asks() const { return globe->onlineTerrainPrompt()->isVisible(); }
    [[nodiscard]] bool isOnline() const { return ground->heightSource() == HeightSource::Online; }
    [[nodiscard]] QString credit() const { return globe->readout()->attribution(); }
    ~Window()
    {
        delete window;
        delete ws;
    }
};

/*! \brief Chooses \p choice in the Preferences dialog and applies it, as a user does. */
bool chooseInPreferences(Choice choice)
{
    PreferencesDialog dialog(nullptr);
    auto *combo = dialog.findChild<QComboBox *>(QStringLiteral("onlineTerrain"));
    if (!combo)
        return false;
    combo->setCurrentIndex(combo->findData(int(choice)));
    return QMetaObject::invokeMethod(&dialog, "onApply", Qt::DirectConnection);
}

/*! \brief Picks the row for \p kind in the View tab's Ground list. */
bool pickGround(TerrainDisplayModel *model, HeightSource kind)
{
    openswmmvis::ui::ViewToolbar toolbar(QStringLiteral("View"));
    toolbar.setDisplayModel(model);
    QComboBox *combo = toolbar.surfaceCombo();
    const int row = combo->findData(int(kind));
    if (row < 0 || !(combo->model()->flags(combo->model()->index(row, 0)) & Qt::ItemIsEnabled))
        return false;
    combo->setCurrentIndex(row);
    return true;
}

} // namespace

class TestOnlineTerrain : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void theGroundFollowsTheDocument();
    void nothingIsDownloadedWithoutAYes_data();
    void nothingIsDownloadedWithoutAYes();
    void showTurnsItOn();
    void aNoIsTakenBack_data();
    void aNoIsTakenBack();
    void notNowHoldsForTheSession();
    void neverTakesItAway();
    void savedProjects_data();
    void savedProjects();
    void olderProjectsStayAsTheyAre();
    void everyOpenDownloadsAgain();
    void anUnreachableServiceLeavesThePlane();
    void theModelNeverUsesIt();
    void thePromptFitsNarrowMaps();
    void picturesCarryTheCredit();
    void theApplicationAsks_data();
    void theApplicationAsks();

private:
    std::unique_ptr<HeightTileServer> m_server;
};

void TestOnlineTerrain::initTestCase()
{
    QCoreApplication::setOrganizationName(QStringLiteral("OpenSWMMOnlineTerrainTests"));
    QCoreApplication::setApplicationName(QStringLiteral("OnlineTerrain"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       output(QStringLiteral("settings")));
    QSettings().clear();
}

void TestOnlineTerrain::init()
{
    m_server = std::make_unique<HeightTileServer>(hill);
    setOnlineTerrainAddressForTests(m_server->address());
    // A choice that changes forgets an earlier "Not now".
    PreferencesManager::instance()->setOnlineTerrain(Choice::Never);
    PreferencesManager::instance()->setOnlineTerrain(Choice::Ask);
}

void TestOnlineTerrain::cleanup()
{
    setOnlineTerrainAddressForTests({});
    m_server.reset();
}

/*! \brief The model alone: online terrain takes only the place of a plane nobody chose, and a
 *  terrain or a mesh of the document takes its place. */
void TestOnlineTerrain::theGroundFollowsTheDocument()
{
    TerrainSource dem;
    dem.path = QStringLiteral("/dem/city.tif");
    const auto is = [](const TerrainDisplayModel &m, HeightSource kind) {
        return m.heightSource() == kind && m.networkPlacement() == defaultNetworkPlacement(kind) &&
               m.meshPlacement() == defaultMeshPlacement(kind);
    };
    QVERIFY(defaultNetworkPlacement(HeightSource::Online) ==
            defaultNetworkPlacement(HeightSource::Terrain));
    QVERIFY(defaultMeshPlacement(HeightSource::Online) ==
            defaultMeshPlacement(HeightSource::Terrain));
    {
        // Not settled yet, then without a place on the Earth: neither asked nor shown.
        TerrainDisplayModel m;
        QSignalSpy offered(&m, &TerrainDisplayModel::onlineOfferedChanged);
        m.setOnlineAvailable(true);
        QVERIFY(!m.onlineOffered() && is(m, HeightSource::ReferencePlane));
        m.setOnlineAvailable(false);
        m.setOnlineUse(OnlineUse::Ask);
        QVERIFY(!m.onlineOffered());
        m.setOnlineAvailable(true); // the map got its coordinate system
        QVERIFY(m.onlineOffered() && is(m, HeightSource::ReferencePlane));
        QCOMPARE(offered.count(), 1);
        // The user's own plane is a choice; it is not asked about.
        m.setHeightSource(HeightSource::ReferencePlane);
        QVERIFY(!m.onlineOffered());
        m.setOnlineUse(OnlineUse::Always);
        QVERIFY(is(m, HeightSource::ReferencePlane));
    }
    {
        // The document's first terrain replaces it; with the terrain gone it is back.
        TerrainDisplayModel m;
        m.setOnlineAvailable(true);
        m.setOnlineUse(OnlineUse::Always);
        QVERIFY(is(m, HeightSource::Online));
        QVERIFY2(!m.hasTerrain(), "online ground is not the document's terrain");
        m.setSource(dem);
        QVERIFY(is(m, HeightSource::Terrain));
        m.setSource({});
        QVERIFY(is(m, HeightSource::Online));
    }
    {
        // So does its first mesh, also when the user chose online terrain.
        TerrainDisplayModel m;
        m.setOnlineAvailable(true);
        m.setHeightSource(HeightSource::Online);
        m.setMeshAvailable(true);
        QVERIFY(is(m, HeightSource::MeshBed));
        m.setHeightSource(HeightSource::Online); // but beside a mesh it can be chosen
        QVERIFY(is(m, HeightSource::Online));
    }
    {
        // A document that has a terrain is never asked.
        TerrainDisplayModel m;
        m.setOnlineAvailable(true);
        m.setSource(dem);
        m.setOnlineUse(OnlineUse::Ask);
        QVERIFY(!m.onlineOffered() && is(m, HeightSource::Terrain));
        m.setOnlineUse(OnlineUse::Always);
        QVERIFY(is(m, HeightSource::Terrain));
    }
}

void TestOnlineTerrain::nothingIsDownloadedWithoutAYes_data()
{
    QTest::addColumn<int>("choice");
    QTest::addColumn<bool>("asks");
    QTest::newRow("ask") << int(Choice::Ask) << true;
    QTest::newRow("never") << int(Choice::Never) << false;
}

void TestOnlineTerrain::nothingIsDownloadedWithoutAYes()
{
    QFETCH(int, choice);
    QFETCH(bool, asks);
    PreferencesManager::instance()->setOnlineTerrain(Choice(choice));
    Window w;
    QVERIFY(w.open());
    QCOMPARE(w.asks(), asks);
    QVERIFY(w.ground->heightSource() == HeightSource::ReferencePlane);
    QTest::qWait(kQuietMs);
    QVERIFY2(m_server->requests.isEmpty(), qPrintable(m_server->requests.join(u' ')));
    QCOMPARE(w.credit(), QString());
    // The same window does download once told to: the count above could have risen.
    QVERIFY(pickGround(w.ground, HeightSource::Online));
    QTRY_VERIFY(!m_server->requests.isEmpty());
}

void TestOnlineTerrain::showTurnsItOn()
{
    Window w;
    QVERIFY(w.open());
    QVERIFY(w.asks());
    OnlineTerrainPrompt *prompt = w.globe->onlineTerrainPrompt();
    const QString text = prompt->findChild<QLabel *>()->text();
    QVERIFY2(text.contains(QStringLiteral("sent to Mapterhorn")), qPrintable(text));
    QTest::mouseClick(prompt->showButton(), Qt::LeftButton);
    QVERIFY(PreferencesManager::instance()->onlineTerrain() == Choice::Always);
    QVERIFY(!w.asks());
    QVERIFY(w.isOnline());
    QTRY_VERIFY(w.globe->showsOnlineTerrain());
    QCOMPARE(w.credit(), QStringLiteral("Terrain © Mapterhorn, Copernicus"));
    // The next project has it without a question.
    Window next;
    QVERIFY(next.open());
    QVERIFY(next.isOnline() && !next.asks());
}

void TestOnlineTerrain::aNoIsTakenBack_data()
{
    QTest::addColumn<bool>("never");     ///< Never in Preferences, else Not now in the 3D view.
    QTest::addColumn<QString>("remedy"); ///< Where the user changes their mind.
    QTest::newRow("not now, Ground list") << false << QStringLiteral("ground");
    QTest::newRow("not now, Preferences Always") << false << QStringLiteral("always");
    QTest::newRow("never, Ground list") << true << QStringLiteral("ground");
    QTest::newRow("never, Preferences Always") << true << QStringLiteral("always");
    QTest::newRow("never, Preferences Ask") << true << QStringLiteral("ask");
}

/*! \brief The owner, 2026-12-19: a "no" must not be final. Each way back works in the project that
 *  is open, without opening it again. */
void TestOnlineTerrain::aNoIsTakenBack()
{
    QFETCH(bool, never);
    QFETCH(QString, remedy);
    Window w;
    QVERIFY(w.open());
    QVERIFY(w.asks());
    if (never)
        QVERIFY(chooseInPreferences(Choice::Never));
    else
        QTest::mouseClick(w.globe->onlineTerrainPrompt()->notNowButton(), Qt::LeftButton);
    QVERIFY(!w.asks());
    QVERIFY(w.ground->heightSource() == HeightSource::ReferencePlane);
    QTest::qWait(kQuietMs);
    QVERIFY(m_server->requests.isEmpty());

    if (remedy == QLatin1String("ground"))
        QVERIFY(pickGround(w.ground, HeightSource::Online));
    else
        QVERIFY(chooseInPreferences(remedy == QLatin1String("ask") ? Choice::Ask : Choice::Always));
    if (remedy == QLatin1String("ask")) {
        QVERIFY(w.asks());
        QTest::mouseClick(w.globe->onlineTerrainPrompt()->showButton(), Qt::LeftButton);
    }
    QVERIFY(w.isOnline());
    QTRY_VERIFY(w.globe->showsOnlineTerrain());
    // Choosing it for one project is not a standing yes.
    if (remedy == QLatin1String("ground"))
        QVERIFY(PreferencesManager::instance()->onlineTerrain() ==
                (never ? Choice::Never : Choice::Ask));
}

void TestOnlineTerrain::notNowHoldsForTheSession()
{
    Window first, second;
    QVERIFY(first.open());
    QVERIFY(second.open());
    QVERIFY(first.asks() && second.asks());
    QTest::mouseClick(first.globe->onlineTerrainPrompt()->notNowButton(), Qt::LeftButton);
    QVERIFY2(!first.asks() && !second.asks(), "one answer is for every open project");
    Window third;
    QVERIFY(third.open());
    QVERIFY(!third.asks());
    QVERIFY(PreferencesManager::instance()->onlineTerrain() == Choice::Ask); // not saved
}

void TestOnlineTerrain::neverTakesItAway()
{
    PreferencesManager::instance()->setOnlineTerrain(Choice::Always);
    Window w;
    QVERIFY(w.open());
    QTRY_VERIFY(w.globe->showsOnlineTerrain());
    QVERIFY(chooseInPreferences(Choice::Never));
    QVERIFY(w.ground->heightSource() == HeightSource::ReferencePlane);
    QVERIFY(!w.globe->showsOnlineTerrain());
    QCOMPARE(w.credit(), QString());
    QTest::qWait(kQuietMs); // what was under way ends
    const auto asked = m_server->requests.size();
    w.globe->update();
    QTest::qWait(kQuietMs);
    QCOMPARE(m_server->requests.size(), asked);
}

void TestOnlineTerrain::savedProjects_data()
{
    QTest::addColumn<int>("saved");  ///< The Ground the user picked before saving.
    QTest::addColumn<int>("choice"); ///< The preference when it is opened.
    QTest::addColumn<int>("opens");
    QTest::addColumn<bool>("asks");
    const int online = int(HeightSource::Online);
    const int plane = int(HeightSource::ReferencePlane);
    QTest::newRow("online, ask") << online << int(Choice::Ask) << plane << true;
    QTest::newRow("online, always") << online << int(Choice::Always) << online << false;
    QTest::newRow("online, never") << online << int(Choice::Never) << plane << false;
    QTest::newRow("plane, ask") << plane << int(Choice::Ask) << plane << false;
    QTest::newRow("plane, always") << plane << int(Choice::Always) << plane << false;
    QTest::newRow("plane, never") << plane << int(Choice::Never) << plane << false;
}

/*! \brief The plan's table for saved projects: opening one never downloads without a standing
 *  yes, not even one saved with online terrain, such as a colleague's. */
void TestOnlineTerrain::savedProjects()
{
    QFETCH(int, saved);
    QFETCH(int, choice);
    QFETCH(int, opens);
    QFETCH(bool, asks);
    const QString project =
        output(saved == int(HeightSource::Online) ? QStringLiteral("saved_online.oswp")
                                                  : QStringLiteral("saved_plane.oswp"));
    QString error;
    {
        Window w;
        QVERIFY(w.open());
        QVERIFY(pickGround(w.ground, HeightSource::Online)); // so that the plane is a choice too
        if (saved != int(HeightSource::Online))
            QVERIFY(pickGround(w.ground, HeightSource(saved)));
        QVERIFY2(ProjectSerializer::saveToFile(project, w.window, &error), qPrintable(error));
    }
    QFile file(project);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(QJsonDocument::fromJson(file.readAll())[u"canvas"][u"terrainDisplay"][u"heightSource"]
                 .toString(),
             saved == int(HeightSource::Online) ? QStringLiteral("online")
                                                : QStringLiteral("reference"));
    PreferencesManager::instance()->setOnlineTerrain(Choice(choice));
    QTest::qWait(kQuietMs);
    m_server->requests.clear();
    Window w;
    QVERIFY(w.open(project));
    QCOMPARE(int(w.ground->heightSource()), opens);
    QVERIFY(w.ground->networkPlacement() == defaultNetworkPlacement(HeightSource(opens)));
    QCOMPARE(w.asks(), asks);
    QTest::qWait(kQuietMs);
    QCOMPARE(!m_server->requests.isEmpty(), opens == int(HeightSource::Online));
}

/*! \brief A project file from before online terrain keeps its flat plane, also under Always. */
void TestOnlineTerrain::olderProjectsStayAsTheyAre()
{
    const QString project = output(QStringLiteral("older.oswp"));
    QString error;
    {
        Window w;
        QVERIFY(w.open());
        QVERIFY2(ProjectSerializer::saveToFile(project, w.window, &error), qPrintable(error));
    }
    const auto rewrite = [&](bool block) {
        QFile file(project);
        if (!file.open(QIODevice::ReadOnly))
            return false;
        QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        QJsonObject canvas = root[u"canvas"].toObject();
        QJsonObject display = canvas[u"terrainDisplay"].toObject();
        display.remove(QStringLiteral("groundChosen"));
        if (block)
            canvas[u"terrainDisplay"] = display;
        else
            canvas.remove(QStringLiteral("terrainDisplay"));
        root[u"canvas"] = canvas;
        return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(root).toJson()) > 0;
    };
    // As this version writes it, nobody chose the plane: the project is asked about.
    {
        Window w;
        QVERIFY(w.open(project));
        QVERIFY(w.asks());
    }
    for (const bool block : {true, false}) {
        QVERIFY(rewrite(block));
        PreferencesManager::instance()->setOnlineTerrain(Choice::Always);
        Window w;
        QVERIFY(w.open(project));
        QVERIFY(w.ground->heightSource() == HeightSource::ReferencePlane);
        PreferencesManager::instance()->setOnlineTerrain(Choice::Ask);
        QVERIFY(!w.asks());
    }
    QTest::qWait(kQuietMs);
    QVERIFY(m_server->requests.isEmpty());
}

/*! \brief The owner, 2026-12-19: the latest terrain is always fetched. Nothing is kept on disk or
 *  from one window to the next. */
void TestOnlineTerrain::everyOpenDownloadsAgain()
{
    PreferencesManager::instance()->setOnlineTerrain(Choice::Always);
    QStringList first;
    {
        Window w;
        QVERIFY(w.open());
        QTRY_VERIFY(w.globe->showsOnlineTerrain());
        first = m_server->requests;
    }
    QVERIFY(!first.isEmpty());
    m_server->requests.clear();
    Window w;
    QVERIFY(w.open());
    QTRY_VERIFY(w.globe->showsOnlineTerrain());
    QVERIFY2(m_server->requests.contains(first.first()), qPrintable(first.first()));
}

void TestOnlineTerrain::anUnreachableServiceLeavesThePlane()
{
    m_server->answer = HeightTileServer::Answer::Unavailable;
    PreferencesManager::instance()->setOnlineTerrain(Choice::Always);
    Window w;
    QVERIFY(w.open());
    QVERIFY(w.isOnline());
    QTRY_VERIFY_WITH_TIMEOUT(w.globe->onlineTerrainUnavailable(), 15000);
    QVERIFY(!w.globe->showsOnlineTerrain());
    QVERIFY(w.globe->heightField().kind() == SurfaceKind::Reference);
    QCOMPARE(w.credit(), QStringLiteral("Online terrain unavailable"));
    // It is tried again by itself.
    m_server->answer = HeightTileServer::Answer::Tile;
    QTRY_VERIFY_WITH_TIMEOUT(w.globe->showsOnlineTerrain(), 30000);
    QCOMPARE(w.credit(), QStringLiteral("Terrain © Mapterhorn, Copernicus"));
}

/*! \brief For display only: the document's active terrain and the model's elevations are the same
 *  with online ground on and off, so nothing that assigns elevations can read it. */
void TestOnlineTerrain::theModelNeverUsesIt()
{
    Window w;
    QVERIFY(w.open());
    const auto inverts = [&] {
        QList<double> out;
        for (int i = 0; i < w.window->modelLayer()->cachedNodeCount(); ++i) {
            double value = 0.0;
            swmm_node_get_invert_elev(w.window->modelLayer()->engine(), i, &value);
            out.append(value);
        }
        return out;
    };
    const QList<double> before = inverts();
    QVERIFY(!before.isEmpty());
    QVERIFY(pickGround(w.ground, HeightSource::Online));
    QTRY_VERIFY(w.globe->showsOnlineTerrain());
    QCOMPARE(w.window->activeTerrain(), nullptr);
    QVERIFY(!w.ground->hasTerrain() && w.ground->source().path.isEmpty());
    QCOMPARE(inverts(), before);
    QVERIFY(pickGround(w.ground, HeightSource::ReferencePlane));
    QCOMPARE(w.window->activeTerrain(), nullptr);
    QCOMPARE(inverts(), before);
}

/*! \brief The question stays inside the map and keeps its whole text, wrapped when narrow. */
void TestOnlineTerrain::thePromptFitsNarrowMaps()
{
    for (const int width : {900, 420}) {
        Window w;
        QVERIFY(w.open({}, width));
        OnlineTerrainPrompt *prompt = w.globe->onlineTerrainPrompt();
        QVERIFY(prompt->isVisible());
        auto *text = prompt->findChild<QLabel *>();
        for (QWidget *part :
             {static_cast<QWidget *>(text), static_cast<QWidget *>(prompt->showButton()),
              static_cast<QWidget *>(prompt->notNowButton())}) {
            const QRect in(part->mapTo(w.globe, QPoint(0, 0)), part->size());
            QVERIFY2(w.globe->rect().contains(in), qPrintable(QString::number(width)));
            QVERIFY(prompt->rect().contains(QRect(part->pos(), part->size())));
        }
        QVERIFY2(text->height() >= text->heightForWidth(text->width()),
                 "the text is cut off below");
        prompt->grab().save(output(QStringLiteral("prompt_%1.png").arg(width)));
    }
}

/*! \brief Export Map, Copy and Print (MapCanvas::captureMap()) show the credit, and leave the
 *  question and the other controls out. The scene itself is blank offscreen, so what differs
 *  between two pictures here is what floats on it. */
void TestOnlineTerrain::picturesCarryTheCredit()
{
    Window w;
    QVERIFY(w.open());
    QVERIFY(w.asks());
    const auto picture = [&](const QString &name) {
        QString error;
        const QImage image = w.window->canvas()->captureMap(&error).toImage();
        if (!error.isEmpty())
            qWarning("%s", qPrintable(error));
        image.save(output(name));
        return image;
    };
    const QImage asking = picture(QStringLiteral("picture_asking.png"));
    QVERIFY(!asking.isNull());
    QVERIFY2(w.asks() && w.globe->viewControls()->isVisible(), "the controls are back afterwards");
    QTest::mouseClick(w.globe->onlineTerrainPrompt()->notNowButton(), Qt::LeftButton);
    QVERIFY(!w.asks());
    QVERIFY2(picture(QStringLiteral("picture_plane.png")) == asking, "the question is in it");
    const QPointF compass =
        QPointF(w.globe->viewControls()->mapTo(w.window->canvas(),
                                               w.globe->viewControls()->compassRect().center())) *
        asking.devicePixelRatio();
    QCOMPARE(asking.pixelColor(compass.toPoint()), asking.pixelColor(asking.width() / 2, 4));

    QVERIFY(pickGround(w.ground, HeightSource::Online));
    QTRY_VERIFY(w.globe->showsOnlineTerrain());
    const QImage online = picture(QStringLiteral("picture_online.png"));
    QCOMPARE(online.size(), asking.size());
    const QRect line(0, online.height() * 9 / 10, online.width(), online.height() / 10);
    QVERIFY2(online.copy(line) != asking.copy(line), "no credit in the picture");
}

void TestOnlineTerrain::theApplicationAsks_data()
{
    QTest::addColumn<QString>("model"); ///< Opened in the main window; empty: File, New.
    QTest::addColumn<bool>("asks");
    QTest::newRow("new project") << QString() << true;
    QTest::newRow("no terrain") << fixture(QStringLiteral("scene_network.inp")) << true;
    QTest::newRow("2D mesh") << QStringLiteral(SWMMVIS_SOURCE_DIR) +
                                    QStringLiteral(
                                        "/docs/manual/tutorials/models/coupled_plaza.inp")
                             << false;
}

/*! \brief The real main window: every way a project opens ends in the question, or in the ground
 *  the project has. */
void TestOnlineTerrain::theApplicationAsks()
{
    QFETCH(QString, model);
    QFETCH(bool, asks);
    if (!model.isEmpty()) {
        const QString copy = output(QFileInfo(model).fileName());
        QFile::remove(copy);
        QFile::remove(ProjectSerializer::sidecarPathFor(copy));
        QVERIFY(QFile::copy(model, copy));
        qputenv("SWMMVIS_OPEN_ON_STARTUP", copy.toUtf8());
    }
    qputenv("SWMMVIS_MAP_RENDERER", "3d");
    SWMMVis app(nullptr);
    qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
    app.resize(1200, 800);
    app.show();
    QVERIFY(QTest::qWaitForWindowExposed(&app));
    if (model.isEmpty())
        QVERIFY(QMetaObject::invokeMethod(&app, "onNewProject", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(app.findChildren<SWMMVisProjectWindow *>().size(), 1, 20000);
    auto *window = app.findChildren<SWMMVisProjectWindow *>().first();
    TerrainDisplayModel *ground = window->terrainDisplay();
    if (model.isEmpty()) {
        // A new project is nowhere on the Earth until its map gets a coordinate system.
        QTest::qWait(kQuietMs);
        QVERIFY(!ground->onlineAvailable() && !ground->onlineOffered());
        window->canvas()->setCanvasSRS(
            SpatialReferenceSystem::fromAuthCode(QStringLiteral("EPSG"), 3857, window->canvas()),
            true);
    }
    if (asks) {
        QTRY_VERIFY_WITH_TIMEOUT(ground->onlineOffered(), 20000);
        QVERIFY(window->globeView()->onlineTerrainPrompt()->isVisible());
    } else {
        QTRY_VERIFY_WITH_TIMEOUT(ground->heightSource() == HeightSource::MeshBed, 20000);
        QTest::qWait(kQuietMs);
        QVERIFY(!ground->onlineOffered());
    }
    QVERIFY2(m_server->requests.isEmpty(), qPrintable(m_server->requests.join(u' ')));
    window->setHasChanges(false); // closes without asking to save
}

QTEST_MAIN(TestOnlineTerrain)
#include "test_online_terrain.moc"
