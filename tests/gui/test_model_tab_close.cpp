/**
 * @file test_model_tab_close.cpp
 * @brief A model's tab has a close button, as every tab does; File > Close and the tab's
 *        right-click menu close it too.
 * @details Opens copies of the extension fixture (J1 -> C1 -> O1) in the main window.
 * - Model tabs have a close button, also after a tab moves, and it closes the model (owner
 *   2026-12-08: "there should be the X close button in the viewer for model instances"; until
 *   then a model tab had none); the Welcome tab and other documents keep theirs.
 * - File > Close, on the platform's Close key, closes the current tab while several tabs are open.
 * - The right-click menu on a model tab offers Close.
 * - Each document tab's icon shows its kind (the Welcome page, a model).
 * Each case keeps its inputs, Qt settings and a summary.json beneath the configured verification
 * directory.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "plugins/extensionstateregistry.h"
#include "ui/theme/iconfactory.h"
#include "map/swmmlayerqsgrenderer.h"
#include "map/swmm2dmeshqsgrenderer.h"
#include "map/swmm2dresultsqsgrenderer.h"
#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenu>
#include <QQmlEngine>
#include <QSettings>
#include <QStandardPaths>
#include <QTabBar>
#include <QTest>
#include <QTimer>
#include <memory>

using namespace OpenSWMM::Sdk;
using namespace openswmmvis;

/** @brief Closing tabs in the main window's document area. */
class TestModelTabClose final : public QObject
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
        return QFile::copy(QStringLiteral(MODEL_TAB_CLOSE_FIXTURE_PATH), target) ? target
                                                                                 : QString();
    }
    SWMMVisProjectWindow *window(const QString &input) const
    {
        for (auto *window : mApp->findChildren<SWMMVisProjectWindow *>())
            if (!window->isClosing() && QFileInfo(window->modelFilePath()) == QFileInfo(input))
                return window;
        return nullptr;
    }
    /** @brief Open @p input through File > Open's slot and wait until its session is Ready. */
    bool open(const QString &input) const
    {
        if (!QMetaObject::invokeMethod(mApp.get(), "onOpenProject", Qt::DirectConnection,
                                       Q_ARG(QString, input)))
            return false;
        return QTest::qWaitFor(
            [&] {
                auto *project = window(input);
                return project && mRegistry->session(project->extensionSessionId()).status ==
                                      SessionStatus::Ready;
            },
            60000);
    }
    QMdiArea *area() const { return mApp->findChild<QMdiArea *>("mdiAreaCentral"); }
    QTabBar *tabBar() const { return area()->findChild<QTabBar *>(); }
    int tabOf(QMdiSubWindow *sub) const { return area()->subWindowList().indexOf(sub); }
    bool hasCloseButton(QMdiSubWindow *sub) const
    {
        const int index = tabOf(sub);
        return index >= 0 && (tabBar()->tabButton(index, QTabBar::LeftSide) ||
                              tabBar()->tabButton(index, QTabBar::RightSide));
    }
    QMdiSubWindow *welcome() const
    {
        for (auto *sub : area()->subWindowList())
            if (sub->widget() && sub->widget()->objectName() == "welcomeWidget")
                return sub;
        return nullptr;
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
        QCoreApplication::setOrganizationName("OpenSWMMModelTabCloseTest");
        QCoreApplication::setApplicationName("ModelTabClose");
        const QString directory = QStringLiteral(MODEL_TAB_CLOSE_VERIFICATION_DIRECTORY);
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
        mDirectory = QDir(QStringLiteral(MODEL_TAB_CLOSE_VERIFICATION_DIRECTORY))
                         .filePath(QString::fromLatin1(QTest::currentTestFunction()) + '/' +
                                   QUuid::createUuid().toString(QUuid::WithoutBraces));
        QVERIFY(QDir().mkpath(mDirectory));
        mApp = std::make_unique<SWMMVis>();
        mApp->show();
        QVERIFY(welcome());
    }
    void cleanup()
    {
        if (mApp)
            for (auto *window : mApp->findChildren<SWMMVisProjectWindow *>())
                window->setHasChanges(false);
        mApp.reset();
    }

    /** @brief Model tabs have a close button, before and after a tab moves, and it closes the
     * model; the Welcome tab and a document an extension opens keep theirs. */
    void modelTabsHaveACloseButton()
    {
        const auto first = copyFixture("first.inp");
        const auto second = copyFixture("second.inp");
        QVERIFY(!first.isEmpty() && !second.isEmpty());
        QVERIFY(open(first));
        QVERIFY(open(second));
        // An extension's document joins the area as GuiExtensionHost::openDocumentView adds it.
        auto *document = area()->addSubWindow(new QWidget);
        document->setAttribute(Qt::WA_DeleteOnClose);
        document->show();

        const auto buttons = [&] {
            return QJsonObject{{"first", hasCloseButton(window(first))},
                               {"second", hasCloseButton(window(second))},
                               {"welcome", hasCloseButton(welcome())},
                               {"document", hasCloseButton(document)}};
        };
        const auto before = buttons();
        tabBar()->moveTab(tabOf(window(second)), 0);
        QCoreApplication::processEvents();
        const auto moved = buttons();
        writeSummary({{"before", before},
                      {"afterMovingSecondFirst", moved},
                      {"secondTabIndex", tabOf(window(second))}});
        for (const auto &state : {before, moved}) {
            QVERIFY(state["first"].toBool());
            QVERIFY(state["second"].toBool());
            QVERIFY(state["welcome"].toBool());
            QVERIFY(state["document"].toBool());
        }
        QCOMPARE(tabOf(window(second)), 0);

        // The X closes the model (no save prompt: nothing changed).
        window(second)->setHasChanges(false);
        auto *close = qobject_cast<QAbstractButton *>(
            tabBar()->tabButton(tabOf(window(second)), QTabBar::RightSide)
                ? tabBar()->tabButton(tabOf(window(second)), QTabBar::RightSide)
                : tabBar()->tabButton(tabOf(window(second)), QTabBar::LeftSide));
        QVERIFY(close);
        QTest::mouseClick(close, Qt::LeftButton);
        QVERIFY(QTest::qWaitFor([&] { return !window(second); }, 5000));
        QVERIFY(window(first));
    }

    /** @brief File > Close holds the platform's Close key and closes the current tab while several
     * tabs are open: a model, then Welcome (hidden, as its close button does); with nothing left
     * to close it is disabled. */
    void fileCloseClosesTheCurrentTab()
    {
        const auto first = copyFixture("first.inp");
        const auto second = copyFixture("second.inp");
        QVERIFY(!first.isEmpty() && !second.isEmpty());
        auto *close = mApp->findChild<QAction *>("actionClose");
        auto *fileMenu = mApp->findChild<QMenu *>("menuFile");
        QVERIFY(close && fileMenu);
        const auto keys = QKeySequence::keyBindings(QKeySequence::Close);
        QVERIFY(!keys.isEmpty());
        QVERIFY(open(first));
        QVERIFY(open(second));
        QVERIFY(QTest::qWaitFor([&] { return area()->currentSubWindow() == window(second); }));
        mApp->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(mApp.get()));
        window(first)->setHasChanges(false);
        window(second)->setHasChanges(false);

        int visibleTabs = 0;
        for (auto *sub : area()->subWindowList())
            visibleTabs += sub->isVisible();
        QTest::keySequence(mApp.get(), keys.first());
        const bool secondClosed = QTest::qWaitFor([&] { return !window(second); }, 5000);
        const bool firstStillOpen = window(first) != nullptr;

        area()->setActiveSubWindow(welcome());
        QVERIFY(QTest::qWaitFor([&] { return area()->currentSubWindow() == welcome(); }));
        const bool enabledOnWelcome = close->isEnabled();
        close->trigger();
        const bool welcomeHidden =
            QTest::qWaitFor([&] { return !tabBar()->isTabVisible(tabOf(welcome())); }, 5000);
        const bool firstOpenAfterWelcome = window(first) != nullptr;

        QVERIFY(QTest::qWaitFor([&] { return area()->currentSubWindow() == window(first); }));
        close->trigger();
        const bool firstClosed = QTest::qWaitFor([&] { return !window(first); }, 5000);
        const bool disabledWithNothingOpen = QTest::qWaitFor([&] { return !close->isEnabled(); });

        QJsonArray bound;
        for (const auto &key : close->shortcuts())
            bound.append(key.toString(QKeySequence::PortableText));
        writeSummary({{"inFileMenu", fileMenu->actions().contains(close)},
                      {"shortcuts", bound},
                      {"visibleTabsWhenTheKeyWasPressed", visibleTabs},
                      {"secondClosedByTheKey", secondClosed},
                      {"firstStillOpen", firstStillOpen},
                      {"enabledOnWelcome", enabledOnWelcome},
                      {"welcomeHidden", welcomeHidden},
                      {"firstOpenAfterWelcome", firstOpenAfterWelcome},
                      {"firstClosed", firstClosed},
                      {"disabledWithNothingOpen", disabledWithNothingOpen}});
        QVERIFY(fileMenu->actions().contains(close));
        QCOMPARE(close->shortcuts(), keys);
        QVERIFY(visibleTabs >= 2); // so the key would be ambiguous if a tab held it too
        QVERIFY(secondClosed);
        QVERIFY(firstStillOpen);
        QVERIFY(enabledOnWelcome);
        QVERIFY(welcomeHidden);
        QVERIFY(firstOpenAfterWelcome);
        QVERIFY(firstClosed);
        QVERIFY(disabledWithNothingOpen);
    }

    /** @brief Each document tab's icon shows its kind: the Welcome page, a model. */
    void documentTabsShowTheirKind()
    {
        const auto first = copyFixture("first.inp");
        QVERIFY(!first.isEmpty());
        QVERIFY(open(first));
        const auto welcomeIcon = openswmmvis::ui::IconFactory::icon("Welcome");
        const auto modelIcon = openswmmvis::ui::IconFactory::icon("ModelDocument");
        const auto documentIcon = openswmmvis::ui::IconFactory::icon("ExtensionDocument");
        const auto tabIcon = [&](QMdiSubWindow *sub) { return tabBar()->tabIcon(tabOf(sub)); };
        const auto onWelcome = tabIcon(welcome());
        const auto onModel = tabIcon(window(first));
        writeSummary(
            {{"welcomeTabIsTheWelcomeIcon", onWelcome.cacheKey() == welcomeIcon.cacheKey()},
             {"modelTabIsTheModelIcon", onModel.cacheKey() == modelIcon.cacheKey()},
             {"modelIconDrawn", !modelIcon.pixmap(16).isNull()},
             {"documentIconDrawn", !documentIcon.pixmap(16).isNull()}});
        QVERIFY(!welcomeIcon.isNull() && !modelIcon.isNull() && !documentIcon.isNull());
        QVERIFY(!modelIcon.pixmap(16).isNull());
        QVERIFY(!documentIcon.pixmap(16).isNull());
        QCOMPARE(onWelcome.cacheKey(), welcomeIcon.cacheKey());
        QCOMPARE(onModel.cacheKey(), modelIcon.cacheKey());
    }

    /** @brief Right-clicking a model tab offers Close, which closes that model. */
    void rightClickOnAModelTabOffersClose()
    {
        const auto first = copyFixture("first.inp");
        QVERIFY(!first.isEmpty());
        QVERIFY(open(first));
        auto *project = window(first);
        project->setHasChanges(false);
        const QRect tab = tabBar()->tabRect(tabOf(project));
        QVERIFY(tab.isValid());

        // The menu runs its own event loop: read and answer it from a timer.
        QStringList shown;
        bool chose = false;
        QTimer answer;
        answer.setInterval(20);
        connect(&answer, &QTimer::timeout, this, [&] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!menu)
                return;
            answer.stop();
            for (auto *action : menu->actions())
                if (action->isVisible() && !action->isSeparator())
                    shown << action->text().remove('&');
            for (auto *action : menu->actions())
                if (action->isVisible() && action->text().remove('&') == "Close") {
                    chose = true;
                    action->trigger();
                    break;
                }
            menu->close();
        });
        answer.start();
        QContextMenuEvent event(QContextMenuEvent::Mouse, tab.center(),
                                tabBar()->mapToGlobal(tab.center()));
        QApplication::sendEvent(tabBar(), &event);
        answer.stop();
        const bool closed = QTest::qWaitFor([&] { return !window(first); }, 5000);
        writeSummary({{"menu", QJsonArray::fromStringList(shown)},
                      {"choseClose", chose},
                      {"closed", closed}});
        QVERIFY2(shown.contains("Close"), qPrintable(shown.join(", ")));
        QVERIFY(chose);
        QVERIFY(closed);
    }
};

QTEST_MAIN(TestModelTabClose)
#include "test_model_tab_close.moc"
