/**
 * @file test_extensionmodelfiles.cpp
 * @brief Native acceptance of opening model files (IModelFiles) through the main window's seam.
 * @details Opens copies of the extension fixture (J1 -> C1 -> O1) as GuiExtensionHost does, waits
 * for each session to become Ready, opens one again, and checks what is refused. Each case keeps
 * its inputs, Qt settings and a summary.json beneath the configured verification directory.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "plugins/extensionstateregistry.h"
#include "map/swmmlayerqsgrenderer.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QQmlEngine>
#include <QSettings>
#include <QStandardPaths>
#include <QTest>
#include <memory>

using namespace OpenSWMM::Sdk;
using namespace openswmmvis;

/** @brief Exercise IModelFiles through the main window's private seam. */
class TestExtensionModelFiles final : public QObject
{
    Q_OBJECT
    std::unique_ptr<SWMMVis> mApp;
    ExtensionStateRegistry *mRegistry = nullptr;
    QString mDirectory;

    QString path(const QString &name) const { return QDir(mDirectory).filePath(name); }
    /** @brief Copy the fixture into this case's directory under @p name. */
    QString copyFixture(const QString &name) const
    {
        const auto target = path(name);
        return QFile::copy(QStringLiteral(SDK_MODEL_FILES_FIXTURE_PATH), target) ? target
                                                                                 : QString();
    }
    QList<SWMMVisProjectWindow *> windows() const
    {
        QList<SWMMVisProjectWindow *> open;
        for (auto *window : mApp->findChildren<SWMMVisProjectWindow *>())
            if (!window->isClosing())
                open.append(window);
        return open;
    }
    SWMMVisProjectWindow *window(const QString &input) const
    {
        for (auto *window : windows())
            if (QFileInfo(window->modelFilePath()) == QFileInfo(input))
                return window;
        return nullptr;
    }
    bool ready(const QString &input) const
    {
        auto *project = window(input);
        return project &&
               mRegistry->session(project->extensionSessionId()).status == SessionStatus::Ready;
    }
    QMdiSubWindow *active() const
    {
        return mApp->findChild<QMdiArea *>("mdiAreaCentral")->activeSubWindow();
    }
    void writeSummary(const QJsonObject &summary) const
    {
        QFile file(path("summary.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(summary).toJson());
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("QT_QUICK_BACKEND", "software");
        qunsetenv("SWMMVIS_OPEN_ON_STARTUP");
        qunsetenv("SWMMVIS_GUI_EXTENSION_PATH");
        QCoreApplication::setOrganizationName("OpenSWMMModelFilesTest");
        QCoreApplication::setApplicationName("ModelFiles");
        const QString directory = QStringLiteral(SDK_MODEL_FILES_VERIFICATION_DIRECTORY);
        QVERIFY(QDir().mkpath(directory));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory + "/qt-settings");
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope,
                           directory + "/qt-settings");
        qmlRegisterType<SWMMLayerQSGRenderer>("OpenSWMM", 1, 0, "SWMMLayerQSGRenderer");
        qmlRegisterType<SWMM2DMeshQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DMeshQSGRenderer");
        qmlRegisterType<SWMM2DResultsQSGRenderer>("OpenSWMM", 1, 0, "SWMM2DResultsQSGRenderer");
        mRegistry = ExtensionStateRegistry::instance();
        QVERIFY(mRegistry);
    }
    void init()
    {
        mDirectory = QDir(QStringLiteral(SDK_MODEL_FILES_VERIFICATION_DIRECTORY))
                         .filePath(QString::fromLatin1(QTest::currentTestFunction()) + '/' +
                                   QUuid::createUuid().toString(QUuid::WithoutBraces));
        QVERIFY(QDir().mkpath(mDirectory));
        mApp = std::make_unique<SWMMVis>();
        mApp->show();
    }
    void cleanup()
    {
        if (mApp)
            for (auto *window : windows())
                window->setHasChanges(false);
        mApp.reset();
    }

    /** @brief Gate: two models open and become Ready; opening the first again brings its window
     * to the front and opens no other. */
    void opensModelsAndFocusesOneAlreadyOpen()
    {
        const auto first = copyFixture("first.inp");
        const auto second = copyFixture("second.inp");
        QVERIFY(!first.isEmpty() && !second.isEmpty());
        QString error;
        QVERIFY2(mApp->openModelFile(first, &error), qPrintable(error));
        QVERIFY(error.isEmpty());
        QVERIFY(QTest::qWaitFor([&] { return ready(first); }, 60000));
        QVERIFY2(mApp->openModelFile(second, &error), qPrintable(error));
        QVERIFY(QTest::qWaitFor([&] { return ready(second); }, 60000));
        QVERIFY(QTest::qWaitFor([&] { return active() == window(second); }, 5000));
        const auto beforeAgain = windows().size();

        QVERIFY2(mApp->openModelFile(first, &error), qPrintable(error));
        const bool focused = QTest::qWaitFor([&] { return active() == window(first); }, 5000);
        QTest::qWait(200); // a second window, if one were opening, would show by now
        writeSummary({{"first", first},
                      {"second", second},
                      {"windowsBeforeOpeningAgain", int(beforeAgain)},
                      {"windowsAfterOpeningAgain", int(windows().size())},
                      {"firstFocusedAgain", focused}});
        QCOMPARE(beforeAgain, 2);
        QCOMPARE(windows().size(), 2);
        QVERIFY(focused);
    }

    /** @brief Refusals carry their reasons and open nothing: an empty path, a missing file, a
     * folder, and a file the application does not open as a model or project. */
    void refusesWhatItCannotOpen()
    {
        const auto missing = path("missing.inp");
        const auto folder = path("folder.inp");
        QVERIFY(QDir().mkpath(folder));
        const auto text = path("notes.txt");
        QFile notes(text);
        QVERIFY(notes.open(QIODevice::WriteOnly));
        notes.write("not a model\n");
        notes.close();

        QJsonObject reasons;
        const auto refuse = [&](const char *name, const QString &candidate) {
            QString error;
            const bool opened = mApp->openModelFile(candidate, &error);
            reasons.insert(QString::fromLatin1(name), opened ? QStringLiteral("(opened)") : error);
            return !opened && !error.isEmpty();
        };
        const bool empty = refuse("empty", QString());
        const bool missingRefused = refuse("missing", missing);
        const bool folderRefused = refuse("folder", folder);
        const bool textRefused = refuse("text", text);
        QCoreApplication::processEvents();
        writeSummary({{"reasons", reasons}, {"windows", int(windows().size())}});
        QVERIFY(empty);
        QVERIFY(missingRefused);
        QVERIFY(folderRefused);
        QVERIFY(textRefused);
        QVERIFY2(reasons.value("missing").toString().contains("missing.inp"),
                 qPrintable(reasons.value("missing").toString()));
        QVERIFY2(reasons.value("folder").toString().contains("folder.inp"),
                 qPrintable(reasons.value("folder").toString()));
        QVERIFY2(reasons.value("text").toString().contains("notes.txt"),
                 qPrintable(reasons.value("text").toString()));
        QCOMPARE(windows().size(), 0);
    }
};

QTEST_MAIN(TestExtensionModelFiles)
#include "test_extensionmodelfiles.moc"
