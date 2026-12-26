/**
 * @file test_meshlayerpersistence.cpp
 * @brief The 2D mesh layer's display state survives saving and reopening a project.
 * @details Opens the model and the saved project through the real main window, so the mesh arrives
 * from its asynchronous auto-load, after the project settings have been applied. Every model, mesh
 * and project file is kept beneath MESH_LAYER_PERSISTENCE_OUTPUT.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "layers/swmm2dmeshlayer.h"
#include "map/mapcanvas.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include "map/swmmlayerqsgrenderer.h"
#include "project/projectserializer.h"
#include "render/isublayer.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QQmlEngine>
#include <QSettings>
#include <QStandardPaths>
#include <QTest>
#include <functional>
#include <memory>

/** @brief Save and reopen projects whose 2D mesh layer is not drawn with its defaults. */
class TestMeshLayerPersistence final : public QObject
{
    Q_OBJECT
    std::unique_ptr<SWMMVis> mApp;         ///< Real main window.
    QPointer<SWMMVisProjectWindow> mModel; ///< Window of the model opened last.
    QString mDirectory;                    ///< Retained folder of the current case.

    /** @brief Path of a file in the case's folder. @param[in] name File name. */
    QString path(const QString &name) const { return QDir(mDirectory).filePath(name); }
    /** @brief Write a text file. @param[in] file Path. @param[in] bytes Contents. */
    static bool write(const QString &file, const QByteArray &bytes)
    {
        QFile out(file);
        return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size();
    }
    /** @brief Read a whole file. @param[in] file Path. */
    static QByteArray read(const QString &file)
    {
        QFile in(file);
        return in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray();
    }
    /** @brief Write model.inp, with its mesh inline or in mesh.2dm beside it.
     * @param[in] external Put the mesh in its own file. */
    bool writeModel(bool external) const
    {
        const QByteArray fixture = read(QStringLiteral(MESH_LAYER_PERSISTENCE_FIXTURE));
        const auto mesh = fixture.indexOf("[2D_VERTICES]");
        if (mesh < 0)
            return false;
        if (!external)
            return write(path("model.inp"), fixture);
        return write(path("mesh.2dm"), fixture.mid(mesh)) &&
               write(path("model.inp"),
                     fixture.left(mesh) + "[2D_MESH_FILE]\nFILE mesh.2dm\n");
    }
    /** @brief The current model's mesh layer, or null before its load adopts one. */
    SWMM2DMeshLayer *mesh() const
    {
        if (mModel && mModel->canvas())
            for (auto *layer : mModel->canvas()->layers())
                if (auto *found = qobject_cast<SWMM2DMeshLayer *>(layer))
                    return found;
        return nullptr;
    }
    /** @brief A sublayer of the current mesh layer. @param[in] id Sublayer identity. */
    OpenSWMM::Render::ISublayer *sublayer(const QString &id) const
    {
        return OpenSWMM::Render::ISublayerHost::findSublayer(*mesh(), id);
    }
    /** @brief Open a file as the application does and wait for its mesh to finish loading.
     * @param[in] slot Main window slot: openSingleINP or openProjectFile.
     * @param[in] file Model or project path. @return True when the mesh is on the map. */
    bool open(const char *slot, const QString &file)
    {
        mApp = std::make_unique<SWMMVis>();
        if (!QMetaObject::invokeMethod(mApp.get(), slot, Q_ARG(QString, file)))
            return false;
        return QTest::qWaitFor(
            [this] {
                mModel = mApp->findChild<SWMMVisProjectWindow *>();
                return mesh() && mesh()->sceneGeometryComplete();
            },
            20000);
    }
    /** @brief Destroy the main window and the model it shows. */
    void close()
    {
        if (mModel) {
            mModel->setHasChanges(false);
            delete mModel.data();
        }
        mApp.reset();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
    }
    /** @brief Open the model, change its mesh layer, save the project and reopen it.
     * @param[in] external Keep the mesh in its own file.
     * @param[in] change Edit of the live mesh layer before saving.
     * @param[in] editSaved Optional edit of the saved mesh entry before reopening. */
    void saveAndReopen(bool external, const std::function<void(SWMM2DMeshLayer &)> &change,
                       const std::function<void(QJsonObject &)> &editSaved = {})
    {
        QVERIFY(writeModel(external));
        QVERIFY(open("openSingleINP", path("model.inp")));
        QCOMPARE(mesh()->isExternalMesh(), external);
        QVERIFY(mesh()->isVisible());
        change(*mesh());
        const QString project = path("model.oswp");
        QString error;
        QVERIFY2(ProjectSerializer::saveToFile(project, mModel, &error), qPrintable(error));
        close();

        QJsonObject root = QJsonDocument::fromJson(read(project)).object();
        QJsonArray sessions = root.value("sessions").toArray();
        QJsonObject session = sessions.at(0).toObject();
        QJsonArray layers = session.value("meshLayers").toArray();
        QCOMPARE(layers.size(), 1);
        if (editSaved) {
            QJsonObject entry = layers.at(0).toObject();
            editSaved(entry);
            layers[0] = entry;
            session["meshLayers"] = layers;
            sessions[0] = session;
            root["sessions"] = sessions;
            QVERIFY(write(project, QJsonDocument(root).toJson()));
        }
        QVERIFY(open("openProjectFile", project));
    }
    /** @brief Rows for a mesh in the model file and in its own file. */
    static void meshLocations()
    {
        QTest::addColumn<bool>("external");
        QTest::newRow("inline") << false;
        QTest::newRow("external") << true;
    }

private slots:
    /** @brief Isolate settings and register the canvas types before constructing windows. */
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("QT_QUICK_BACKEND", "software");
        qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
        QCoreApplication::setOrganizationName("OpenSWMMMeshLayerPersistenceTest");
        QCoreApplication::setApplicationName("MeshLayerPersistence");
        const QString output = QStringLiteral(MESH_LAYER_PERSISTENCE_OUTPUT);
        QVERIFY(QDir().mkpath(output));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, output + "/qt-settings");
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, output + "/qt-settings");
        qmlRegisterType<SWMMLayerQSGRenderer>("OpenSWMM", 1, 0, "SWMMLayerQSGRenderer");
        qmlRegisterType<SWMM2DMeshQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DMeshQSGRenderer");
        qmlRegisterType<SWMM2DResultsQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DResultsQSGRenderer");
    }
    /** @brief Start each case in an empty folder of its own. */
    void init()
    {
        QString name = QString::fromLatin1(QTest::currentTestFunction());
        if (QTest::currentDataTag())
            name += '-' + QString::fromLatin1(QTest::currentDataTag());
        mDirectory = QDir(QStringLiteral(MESH_LAYER_PERSISTENCE_OUTPUT)).filePath(name);
        QVERIFY(QDir(mDirectory).removeRecursively());
        QVERIFY(QDir().mkpath(mDirectory));
    }
    /** @brief Close whatever the case left open. */
    void cleanup() { close(); }

    void hiddenLayerStaysHidden_data() { meshLocations(); }
    /** @brief A mesh layer hidden when the project was saved is hidden when it reopens. */
    void hiddenLayerStaysHidden()
    {
        QFETCH(bool, external);
        saveAndReopen(external, [](SWMM2DMeshLayer &layer) { layer.setVisible(false); });
        if (QTest::currentTestFailed())
            return;
        QVERIFY(!mesh()->isVisible());
        // Restoring display state is not an edit.
        QVERIFY(!mModel->hasChanges());
    }

    void sublayersStayOff_data() { meshLocations(); }
    /** @brief Sublayers switched off, and the layer's styling, reopen as they were saved. */
    void sublayersStayOff()
    {
        QFETCH(bool, external);
        QStringList ids;
        saveAndReopen(external, [&ids](SWMM2DMeshLayer &layer) {
            for (auto *row : layer.sublayers()) {
                row->setVisible(false);
                ids << row->id();
            }
            layer.setHillshadeAzimuth(90.0);
            layer.setContourIntervalCount(17);
            layer.setActiveMesh(false);
        });
        if (QTest::currentTestFailed())
            return;
        QVERIFY(ids.contains("mesh.fill"));
        QVERIFY(mesh()->isVisible());
        for (const QString &id : std::as_const(ids)) {
            QVERIFY2(sublayer(id), qPrintable(id));
            QVERIFY2(!sublayer(id)->isVisible(), qPrintable(id));
        }
        QCOMPARE(mesh()->hillshadeAzimuth(), 90.0);
        QCOMPARE(mesh()->contourIntervalCount(), 17);
        QVERIFY(!mesh()->isActiveMesh());
        QVERIFY(!mModel->hasChanges());
    }

    /** @brief A project saved before the layer's visibility was written reopens with it shown. */
    void projectWithoutVisibilityOpensShown()
    {
        saveAndReopen(
            true, [](SWMM2DMeshLayer &layer) { layer.setVisible(false); },
            [](QJsonObject &entry) { entry.remove("visible"); });
        if (QTest::currentTestFailed())
            return;
        QVERIFY(mesh()->isVisible());
        QVERIFY(sublayer("mesh.fill")->isVisible());
    }
};

/** @brief Run the cases without the user's extensions.
 * @param[in] argc QtTest argument count. @param[in] argv QtTest arguments.
 * @return QtTest exit status. */
int main(int argc, char **argv)
{
    QList<QByteArray> storage;
    for (int i = 0; i < argc; ++i)
        storage.append(argv[i]);
    storage.append("--no-extensions");
    QList<char *> applicationArguments;
    for (auto &value : storage)
        applicationArguments.append(value.data());
    applicationArguments.append(nullptr);
    int applicationCount = storage.size();
    QApplication application(applicationCount, applicationArguments.data());
    TestMeshLayerPersistence test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_meshlayerpersistence.moc"
