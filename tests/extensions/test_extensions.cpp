/**
 * @file test_extensions.cpp
 * @brief GUI integration coverage for extension loading, lifecycle and host isolation.
 * @details Uses reviewable INI settings and verification outputs beneath tests/verification. Loads compiled Qt plugins, checks safe mode and crash recovery, exercises jobs, and can load a separately built installed-SDK example.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/extensionmanager.h"
#include "plugins/guiextensionhost.h"
#include "plugins/extensionpreferences.h"
#include "plugins/extensionattributes.h"
#include "plugins/extensionstateregistry.h"
#include "plugins/extensionnetwork.h"
#include "ai/aiconnections.h"
#include "../ai/standinserver.h"
#include "sdk/ITimeSeriesLayers.hpp"
#include "sdk/IPreviewLayers.hpp"
#include "sdk/IProcessNetworkSettings.hpp"
#include "sdk/IStatusBarItems.hpp"
#include "sdk/IAgentTools.hpp"
#include "sdk/IScenarioService.hpp"
#include "ui/toolbars/compacttoolbarcontroller.h"
#include <QDir>
#include <QDockWidget>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QTextBlock>
#include <QStandardPaths>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QScopeGuard>
#include <QTest>
#include <QSignalSpy>
#include <QStatusBar>
#include <QThread>
#include <QToolBar>
#include <QToolButton>
#include <QMdiSubWindow>
#include <atomic>
#include <stdexcept>

using namespace openswmmvis;
using namespace OpenSWMM::Sdk;

/** @brief Isolated tests for native extension discovery, UI ownership and service policies. */
class GuiExtensionsTest : public QObject
{
    Q_OBJECT
    std::unique_ptr<QSettings> settings;
    QMainWindow window;
    QMdiArea *mdi = nullptr;
    std::unique_ptr<GuiExtensionHost> host(const QString &id)
    {
        ExtensionUiBridge bridge;
        bridge.addTab = [](const RibbonTabSpec &, const QHash<QString, QPointer<QAction>> &) {
            return true;
        };
        bridge.removeTab = [](const QString &) {};
        return std::make_unique<GuiExtensionHost>(id, ExtensionManager::buildManifest(), &window,
                                                  mdi, std::move(bridge), settings.get());
    }
private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QDir().mkpath(SDK_VERIFICATION_DIRECTORY);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           QStringLiteral(SDK_VERIFICATION_DIRECTORY "/qt-settings"));
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope,
                           QStringLiteral(SDK_VERIFICATION_DIRECTORY "/qt-settings"));
        mdi = new QMdiArea(&window);
        window.setCentralWidget(mdi);
    }
    void init()
    {
        settings = std::make_unique<QSettings>(
            QStringLiteral(SDK_VERIFICATION_DIRECTORY "/settings.ini"), QSettings::IniFormat);
        settings->clear();
    }
    void combinedDataSettingsMoveOnce()
    {
        const QString old = "extensions/openswmm.gui.data/", next = "extensions/org.hydrocouple.swmmvis.data.";
        settings->setValue("extensions/enabled/openswmm.gui.data", false);
        settings->setValue(old + "ribbonPlacement", "separate");
        settings->setValue(old + "previewLimit", 750);
        settings->setValue(old + "usgsApiKey", "test-key");
        settings->setValue(old + "toolbox/sites/open", true);
        // A value the new component already has is the user's later choice.
        settings->setValue(next + "terrain/previewLimit", 20);
        const auto start = [this] {
            ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
            manager.setBundledDirectory(QStringLiteral(SDK_VERIFICATION_DIRECTORY "/no-extensions"));
            manager.start([](const QString &) { return nullptr; }, false);
        };
        start();
        for (const QString part : {"terrain", "usgs", "noaa"}) {
            QCOMPARE(settings->value("extensions/enabled/org.hydrocouple.swmmvis.data." + part).toBool(), false);
            QVERIFY(settings->contains("extensions/enabled/org.hydrocouple.swmmvis.data." + part));
            QCOMPARE(settings->value(next + part + "/ribbonPlacement").toString(), QString("separate"));
            // The key goes only to the component that uses it.
            QCOMPARE(settings->contains(next + part + "/usgsApiKey"), part == "usgs");
        }
        QCOMPARE(settings->value(next + "terrain/previewLimit").toInt(), 20);
        QCOMPARE(settings->value(next + "usgs/previewLimit").toInt(), 750);
        QVERIFY(!settings->contains(next + "noaa/previewLimit"));
        QCOMPARE(settings->value(next + "usgs/usgsApiKey").toString(), QString("test-key"));
        QCOMPARE(settings->value(next + "usgs/toolbox/sites/open").toBool(), true);
        for (const auto &key : settings->allKeys())
            QVERIFY2(!key.contains("openswmm.gui.data"), qPrintable(key));
        // A later start leaves a changed choice alone.
        settings->setValue("extensions/enabled/org.hydrocouple.swmmvis.data.usgs", true);
        start();
        QCOMPARE(settings->value("extensions/enabled/org.hydrocouple.swmmvis.data.usgs").toBool(), true);
    }
    void manifestGates()
    {
        const auto expected = ExtensionManager::buildManifest();
        QVERIFY(!expected.qtVersion.isEmpty());
        auto plugin = expected;
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.qtVersion = "0.0.0";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).contains("qt"));
        plugin = expected;
        plugin.arch = "foreign";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).contains("arch"));
        plugin = expected;
        plugin.compilerAbi = "foreign";
        QVERIFY(
            ExtensionManager::compatibilityError(expected, plugin, false).contains("compilerAbi"));
        plugin = expected;
        plugin.sdkApiVersion = "99.0";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false)
                    .contains("sdkApiVersion"));
        plugin = expected;
        plugin.sdkApiVersion = "1.0";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.1";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.2";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.3";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.4";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.5";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.6";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.7";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.8";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.9";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.10";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.11";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.12";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.13";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.14";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.15";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false).isEmpty());
        plugin.sdkApiVersion = "1.16";
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false)
                    .contains("sdkApiVersion"));
        auto olderHost = expected;
        olderHost.sdkApiVersion = "1.13";
        plugin.sdkApiVersion = "1.14";
        QVERIFY(ExtensionManager::compatibilityError(olderHost, plugin, false)
                    .contains("sdkApiVersion"));
        olderHost.sdkApiVersion = "1.9";
        plugin.sdkApiVersion = "1.10";
        QVERIFY(ExtensionManager::compatibilityError(olderHost, plugin, false)
                    .contains("sdkApiVersion"));
        olderHost.sdkApiVersion = "1.11";
        plugin.sdkApiVersion = "1.12";
        QVERIFY(ExtensionManager::compatibilityError(olderHost, plugin, false)
                    .contains("sdkApiVersion"));
        olderHost.sdkApiVersion = "1.10";
        plugin.sdkApiVersion = "1.11";
        QVERIFY(ExtensionManager::compatibilityError(olderHost, plugin, false)
                    .contains("sdkApiVersion"));
        olderHost.sdkApiVersion = "1.1";
        plugin.sdkApiVersion = "1.2";
        QVERIFY(ExtensionManager::compatibilityError(olderHost, plugin, false)
                    .contains("sdkApiVersion"));
        plugin = expected;
        plugin.engineAbiTag = "foreign";
        QString warning;
        QVERIFY(ExtensionManager::compatibilityError(expected, plugin, false, &warning).isEmpty());
        QVERIFY(warning.contains("engineAbiTag"));
        QVERIFY(
            ExtensionManager::compatibilityError(expected, plugin, true).contains("engineAbiTag"));
    }
    /** @brief Agent tools (SDK 1.15): one extension offers a tool, another calls it, and every
     *  call is answered once or dropped with its caller. */
    void agentToolsAreShared()
    {
        const auto make = [&](const QString &extension) {
            return std::make_unique<GuiExtensionHost>(extension, ExtensionManager::buildManifest(),
                                                      &window, mdi, ExtensionUiBridge{},
                                                      settings.get());
        };
        auto owner = make("org.example.owner");
        auto caller = make("org.example.caller");
        auto *offers = qobject_cast<IAgentTools *>(owner->lifetime());
        auto *calls = qobject_cast<IAgentTools *>(caller->lifetime());
        QVERIFY(offers && calls);
        QObject context;
        int changes = 0;
        caller->observe(&context, [&](const QString &event, const QVariantMap &) {
            changes += event == "agentToolsChanged";
        });
        AgentTool tool;
        tool.name = "echo";
        tool.title = "Echo";
        tool.description = "Repeat a text.";
        tool.schema = {{"type", "object"}};
        tool.kind = AgentToolKind::Network;
        auto life = std::make_unique<QObject>();
        std::function<void(const AgentToolResult &)> held;
        QUuid cancelled;
        const auto run = [&](const QUuid &, const QJsonObject &arguments, auto answer) {
            if (arguments["throw"].toBool())
                throw std::runtime_error("broken");
            if (arguments["hold"].toBool()) {
                held = answer;
                return;
            }
            answer({arguments["text"].toString(), false});
            answer({"again", false}); // Ignored.
        };
        const auto cancel = [&](const QUuid &id) {
            cancelled = id;
            if (held)
                std::exchange(held, nullptr)({"Stopped.", true});
        };
        QString error;
        auto bad = tool;
        bad.name = "not a name";
        QVERIFY(!offers->addAgentTool(bad, life.get(), run, cancel, &error) && !error.isEmpty());
        bad = tool;
        bad.schema = {};
        QVERIFY(!offers->addAgentTool(bad, life.get(), run, cancel, &error));
        QVERIFY(!offers->addAgentTool(tool, nullptr, run, cancel, &error));
        QVERIFY(offers->addAgentTool(tool, life.get(), run, cancel, &error));
        QVERIFY(!offers->addAgentTool(tool, life.get(), run, cancel, &error)); // The name is taken.
        QCOMPARE(changes, 1);
        QCOMPARE(calls->agentTools().size(), 1);
        QCOMPARE(calls->agentTools()[0].extensionId, QString("org.example.owner"));
        QCOMPARE(calls->agentTools()[0].tool.kind, AgentToolKind::Network);

        QStringList answers;
        const auto receive = [&](const AgentToolResult &result) {
            answers += (result.isError ? "! " : "") + result.text;
        };
        const auto call = [&](const QJsonObject &arguments, QObject *receiver) {
            return calls->callAgentTool("org.example.owner", "echo", arguments, receiver, receive,
                                        &error);
        };
        QVERIFY(calls->callAgentTool("org.example.owner", "gone", {}, &context, receive, &error)
                    .isNull());
        QVERIFY(!call({{"text", "hello"}}, &context).isNull());
        QVERIFY(answers.isEmpty()); // Never before the call has returned.
        QTRY_COMPARE(answers, QStringList{"hello"});
        call({{"throw", true}}, &context);
        QTRY_COMPARE(answers.size(), 2);
        QVERIFY(answers[1].startsWith("! ") && answers[1].contains("broken"));
        // Only the caller can stop its call, which is then still answered.
        const auto stopped = call({{"hold", true}}, &context);
        offers->cancelAgentTool(stopped);
        QVERIFY(cancelled.isNull());
        calls->cancelAgentTool(stopped);
        QCOMPARE(cancelled, stopped);
        QTRY_COMPARE(answers.size(), 3);
        // A caller's context that goes stops the call and gets no answer.
        auto receiver = std::make_unique<QObject>();
        const auto dropped = call({{"hold", true}}, receiver.get());
        receiver.reset();
        QCOMPARE(cancelled, dropped);
        // A tool that goes fails its calls.
        call({{"hold", true}}, &context);
        life.reset();
        QTRY_COMPARE(answers.size(), 4);
        QVERIFY(answers[3].startsWith("! "));
        QVERIFY(calls->agentTools().isEmpty());
        // So does an extension that stops, and one that stops leaves no calls.
        QVERIFY(offers->addAgentTool(tool, &context, run, cancel, &error));
        call({{"hold", true}}, &context);
        owner.reset();
        QTRY_COMPARE(answers.size(), 5);
        QVERIFY(calls->agentTools().isEmpty());
        caller->prepareShutdown();
        QVERIFY(call({}, &context).isNull());
        QCOMPARE(answers.size(), 5);
    }
    /** @brief AI connections (SDK 1.15): an extension names a connection and never gets its key; a
     *  request ends with its context and its extension. */
    void aiConnectionsKeepTheKey()
    {
        const QString key = "made-up-key-0123456789";
        StandInServer server;
        QFile file(QStringLiteral(SDK_AI_DATA_DIRECTORY "/responses_text.sse"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        server.answer = file.readAll();
        ExtensionNetwork policy(settings.get());
        AiConnections connections(&policy, settings.get(),
                                  std::make_unique<SessionCredentialStore>());
        settings->remove("ai");
        const auto make = [&] {
            ExtensionUiBridge bridge;
            bridge.ai = &connections;
            return std::make_unique<GuiExtensionHost>("org.openswmm.ai-tool",
                                                      ExtensionManager::buildManifest(), &window,
                                                      mdi, std::move(bridge), settings.get());
        };
        auto service = make();
        auto *ai = qobject_cast<IAiConnections *>(service->lifetime());
        QVERIFY(ai && ai->aiConnections().isEmpty());
        AiPart part;
        part.text = "Hello";
        AiRequest request;
        request.messages.append({AiMessage::Role::User, {part}, {}, {}});
        QObject context;
        QList<AiReply> replies;
        const auto receive = [&](const AiReply &reply) { replies.append(reply); };
        QString error;
        QVERIFY(ai->sendAiRequest({}, request, &context, {}, receive, &error).isNull());
        QVERIFY(error.contains("Preferences"));

        int changes = 0;
        service->observe(&context, [&](const QString &event, const QVariantMap &) {
            changes += event == "aiConnectionsChanged";
        });
        AiConnection connection;
        connection.name = "Test";
        connection.format = AiConnection::Format::OpenAiResponses;
        connection.address = QUrl(server.address());
        connection.model = "model-x";
        connections.save(connection, key, &context, [](const QString &e) { QCOMPARE(e, QString()); });
        QCOMPARE(changes, 1);
        const auto listed = ai->aiConnections();
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed[0].host, QString("127.0.0.1"));
        QVERIFY(listed[0].isDefault && listed[0].problem.isEmpty());
        connections.setPermission(listed[0].id, {"org.openswmm.ai-tool", "AI tool", true});

        // Refused before anything is sent.
        QVERIFY(ai->sendAiRequest("gone", request, &context, {}, receive, &error).isNull());
        QVERIFY(ai->sendAiRequest({}, request, nullptr, {}, receive, &error).isNull());
        QVERIFY(ai->sendAiRequest({}, {}, &context, {}, receive, &error).isNull());
        QCOMPARE(server.requests.size(), 0);

        QString text;
        QVERIFY(!ai->sendAiRequest({}, request, &context,
                                   [&](const AiDelta &delta) { text += delta.text; }, receive,
                                   &error).isNull());
        QTRY_COMPARE(replies.size(), 1);
        QCOMPARE(text, QString("Both peak at 1.2."));
        QCOMPARE(replies[0].stop, AiReply::Stop::Finished);
        QCOMPARE(server.requests[0].headers.value("authorization"), "Bearer " + key.toUtf8());
        QCOMPARE(connections.tokensByExtension(listed[0].id).value("org.openswmm.ai-tool").output, 89);

        // A receiver that throws is contained.
        int thrown = 0;
        ai->sendAiRequest({}, request, &context, {}, [&](const AiReply &) {
            ++thrown;
            throw std::runtime_error("receiver");
        }, &error);
        QTRY_COMPARE(thrown, 1);

        // Stopped by the extension: still answered. Stopped with its context: never answered.
        server.stall = true;
        const auto stopped = ai->sendAiRequest({}, request, &context, {}, receive, &error);
        QTRY_COMPARE(server.requests.size(), 3);
        ai->cancelAiRequest(stopped);
        QTRY_COMPARE(replies.size(), 2);
        QVERIFY(replies[1].cancelled);
        auto closed = std::make_unique<QObject>();
        ai->sendAiRequest({}, request, closed.get(), {}, receive, &error);
        QTRY_COMPARE(server.requests.size(), 4);
        QTRY_VERIFY(!server.findChildren<QTcpSocket *>().isEmpty());
        closed.reset();
        QTRY_VERIFY(server.findChildren<QTcpSocket *>().isEmpty()); // The transfer has ended.
        // Stopped with the extension.
        ai->sendAiRequest({}, request, service->lifetime(), {}, receive, &error);
        QTRY_COMPARE(server.requests.size(), 5);
        service->prepareShutdown();
        QVERIFY(ai->sendAiRequest({}, request, &context, {}, receive, &error).isNull());
        QVERIFY(ai->aiConnections().isEmpty());
        service.reset();
        QTRY_VERIFY(server.findChildren<QTcpSocket *>().isEmpty());
        // Destroyed while its own lifetime is the context.
        service = make();
        ai = qobject_cast<IAiConnections *>(service->lifetime());
        ai->sendAiRequest({}, request, service->lifetime(), {}, receive, &error);
        service.reset();
        QTest::qWait(50);
        QCOMPARE(replies.size(), 2);
        // Work offline says so before a question is asked.
        settings->setValue("extensions/network/offline", true);
        service = make();
        ai = qobject_cast<IAiConnections *>(service->lifetime());
        QVERIFY(!ai->aiConnections()[0].problem.isEmpty());
        settings->remove("extensions/network/offline");
        settings->sync();
        QFile saved(settings->fileName());
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(!saved.readAll().contains(key.toUtf8()));
        settings->remove("ai");
    }
    /** @brief The user is asked once whether an extension may use a connection; nothing is sent
     *  before a yes, and withdrawing it stops what is running. */
    void aiConnectionsAskTheUser()
    {
        StandInServer server;
        server.stall = true;
        server.answer = "data: {}\n\n";
        ExtensionNetwork policy(settings.get());
        settings->remove("ai");
        AiConnections connections(&policy, settings.get(),
                                  std::make_unique<SessionCredentialStore>());
        QObject context;
        AiConnection connection;
        connection.name = "<b>Office</b>";
        connection.format = AiConnection::Format::OpenAiResponses;
        connection.address = QUrl(server.address());
        connection.model = "model-x";
        connection.secret = AiConnection::Secret::None;
        connections.save(connection, {}, &context, [](const QString &e) { QCOMPARE(e, QString()); });
        const auto id = connections.defaultId();
        const auto make = [&](const QString &extension) {
            ExtensionUiBridge bridge;
            bridge.ai = &connections;
            return std::make_unique<GuiExtensionHost>(extension, ExtensionManager::buildManifest(),
                                                      &window, mdi, std::move(bridge),
                                                      settings.get());
        };
        auto service = make("org.example.one");
        auto *ai = qobject_cast<IAiConnections *>(service->lifetime());
        AiPart part;
        part.text = "Hello";
        AiRequest request;
        request.messages.append({AiMessage::Role::User, {part}, {}, {}});
        QList<AiReply> replies;
        const auto receive = [&](const AiReply &reply) { replies.append(reply); };
        QString error;
        const auto send = [&](QObject *owner) {
            return ai->sendAiRequest({}, request, owner, {}, receive, &error);
        };
        // Questions that are still open; a closed one is deleted later.
        const auto questions = [&] {
            QList<QMessageBox *> open;
            for (auto *box : window.findChildren<QMessageBox *>("aiPermission"))
                if (!box->isHidden())
                    open.append(box);
            return open;
        };
        const auto press = [&](const QString &text) {
            const auto open = questions();
            QCOMPARE(open.size(), 1);
            for (auto *button : open[0]->buttons())
                if (button->text() == text) {
                    button->click();
                    return;
                }
            QFAIL("no such button");
        };
        window.show();

        // Two requests, one question; a request that is stopped, or whose context goes, needs none.
        const auto first = send(&context);
        QVERIFY(!first.isNull());
        auto closing = std::make_unique<QObject>();
        send(closing.get());
        QCOMPARE(questions().size(), 1);
        QVERIFY(questions()[0]->text().contains("org.example.one"));
        QVERIFY(questions()[0]->text().contains("<b>Office</b>"));
        QCOMPARE(questions()[0]->textFormat(), Qt::PlainText);
        QCOMPARE(questions()[0]->defaultButton()->text(), QString("Don't allow"));
        ai->cancelAiRequest(first);
        QCOMPARE(replies.size(), 0); // Never inside the call.
        QTRY_COMPARE(replies.size(), 1);
        QVERIFY(replies[0].cancelled);
        QCOMPARE(questions().size(), 1);
        closing.reset();
        QCOMPARE(questions().size(), 0);
        QCOMPARE(connections.permission(id, "org.example.one"),
                 AiConnections::Permission::NotAsked);

        // No: remembered, and told to the extension without another question.
        send(&context);
        press("Don't allow");
        QCOMPARE(replies.size(), 2);
        QCOMPARE(replies[1].stop, AiReply::Stop::Error);
        QVERIFY(replies[1].detail.contains("Preferences"));
        QVERIFY(send(&context).isNull());
        QVERIFY(error.contains("Preferences"));
        QVERIFY(!ai->aiConnections()[0].problem.isEmpty());
        QCOMPARE(questions().size(), 0);
        QCOMPARE(server.requests.size(), 0);

        // Yes: every waiting request goes. It is this extension's answer only.
        auto other = make("org.example.two");
        ai = qobject_cast<IAiConnections *>(other->lifetime());
        send(&context);
        send(&context);
        press("Allow");
        QTRY_COMPARE(server.requests.size(), 2);
        send(&context);
        QTRY_COMPARE(server.requests.size(), 3);
        QCOMPARE(questions().size(), 0);
        QCOMPARE(connections.permission(id, "org.example.one"), AiConnections::Permission::Denied);

        // Withdrawn: what is running stops.
        connections.setPermission(id, {"org.example.two", "Two", false});
        QTRY_COMPARE(replies.size(), 5);
        QVERIFY(replies[4].cancelled);

        // An extension that stops takes its question with it.
        auto third = make("org.example.three");
        ai = qobject_cast<IAiConnections *>(third->lifetime());
        send(third->lifetime());
        QCOMPARE(questions().size(), 1);
        third.reset();
        QCOMPARE(questions().size(), 0);
        QCOMPARE(replies.size(), 5);
        window.hide();
        settings->remove("ai");
    }
    /** @brief Scenarios (SDK 1.14): a Ready, current generation only; the host names the
     *  extension in a commit; a destroyed context drops the reply. */
    void scenarioCapabilityTargetsReadyGeneration()
    {
        ExtensionStateRegistry registry;
        QObject owner;
        const auto id = registry.registerSession(&owner, {QUuid::createUuid(), "Scenario model"});
        const auto generation = registry.beginLoad(id);
        registry.finishLoad(id, generation, true);
        int calls = 0;
        QString created, committed;
        std::function<void(const ScenarioResult &)> createDone, commitDone;
        ExtensionUiBridge bridge;
        bridge.scenarioState = [](const QUuid &) {
            ScenarioState state;
            state.available = true;
            state.scenario = "Baseline";
            return state;
        };
        bridge.createScenario = [&](const QUuid &, const QString &name, const QString &,
                                    std::function<void(const ScenarioResult &)> done, QString *) {
            ++calls;
            created = name;
            createDone = std::move(done);
            return true;
        };
        bridge.commitScenario = [&](const QUuid &, const QString &message,
                                    std::function<void(const ScenarioResult &)> done, QString *) {
            ++calls;
            committed = message;
            commitDone = std::move(done);
            return true;
        };
        GuiExtensionHost service("org.openswmm.scenario-tool", ExtensionManager::buildManifest(),
                                 &window, mdi, std::move(bridge), settings.get(), nullptr,
                                 &registry);
        auto *scenarios = qobject_cast<IScenarioService *>(service.lifetime());
        QVERIFY(scenarios);
        QCOMPARE(scenarios->scenarioState(id).scenario, QStringLiteral("Baseline"));

        // A stale generation, an unknown session and an empty summary never reach the application.
        QString error;
        QVERIFY(!scenarios->createScenario(id, generation + 1, "Storm", {}, nullptr, {}, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!scenarios->commit(QUuid::createUuid(), generation, "Apply", {}, {}, nullptr, {},
                                   &error));
        QVERIFY(!scenarios->commit(id, generation, "  ", {}, {}, nullptr, {}, &error));
        QCOMPARE(calls, 0);

        // The name is trimmed; the reply is dropped once its context is gone.
        int replies = 0;
        {
            QObject context;
            QVERIFY(scenarios->createScenario(
                id, generation, "  Storm ", {}, &context,
                [&](const ScenarioResult &) { ++replies; }, &error));
        }
        QCOMPARE(created, QStringLiteral("Storm"));
        ScenarioResult done;
        done.ok = true;
        createDone(done);
        QCOMPARE(replies, 0);

        // The message ends with the tool and the extension, named by the host.
        QObject context;
        QVERIFY(scenarios->commit(
            id, generation, "Apply design storm DS100", "100-year, 24 h", "Design storm builder",
            &context, [&](const ScenarioResult &r) { replies += r.ok; }, &error));
        QCOMPARE(committed, QStringLiteral("Apply design storm DS100\n\n100-year, 24 h\n\nMade "
                                           "with Design storm builder "
                                           "(org.openswmm.scenario-tool)."));
        commitDone(done);
        QCOMPARE(replies, 1);
        QVERIFY(scenarios->commit(id, generation, "Apply", {}, {}, nullptr, {}, &error));
        QCOMPARE(committed,
                 QStringLiteral("Apply\n\nMade with the org.openswmm.scenario-tool extension."));
    }
    /** @brief Discover the optional observation capability and refuse stale/closed targets. */
    void timeSeriesCapabilityTargetsReadyGeneration()
    {
        ExtensionStateRegistry registry;
        QObject owner, receiver;
        const auto id = registry.registerSession(&owner, {QUuid::createUuid(), "Series model"});
        const auto generation = registry.beginLoad(id);
        registry.finishLoad(id, generation, true);
        GuiExtensionHost service("org.openswmm.series-service", ExtensionManager::buildManifest(),
                                 &window, mdi, {}, settings.get(), nullptr, &registry);
        auto *capability = qobject_cast<ITimeSeriesLayers *>(service.lifetime());
        QVERIFY(capability);
        int calls = 0;
        service.setTimeSeriesControls(
            [&calls](const TimeSeriesImportRequest &, QObject *,
                     std::function<void(const TimeSeriesImportResult &)>, QString *) -> IJob * {
                ++calls;
                return nullptr;
            },
            [](const QUuid &) {
                QList<TimeSeriesLayerInfo> entries;
                for (int i = 0; i < 1002; ++i)
                    entries.append({QString::number(i), "dataset", "Observations", "data.gpkg", 2});
                return entries;
            });
        QCOMPARE(capability->timeSeriesLayers(id).size(), 1000);
        QVERIFY(capability->timeSeriesLayers(QUuid::createUuid()).isEmpty());
        TimeSeriesImportRequest request{id, generation, QUuid::createUuid(), "source.json", "data.gpkg"};
        QString error;
        capability->importTimeSeries(request, &receiver, [](const TimeSeriesImportResult &) {}, &error);
        QCOMPARE(calls, 1);
        QVERIFY(error.isEmpty());
        ++request.loadGeneration;
        capability->importTimeSeries(request, &receiver, [](const TimeSeriesImportResult &) {}, &error);
        QCOMPARE(calls, 1);
        QVERIFY(!error.isEmpty());
        service.prepareShutdown();
        QVERIFY(capability->timeSeriesLayers(id).isEmpty());
        request.loadGeneration = generation;
        capability->importTimeSeries(request, &receiver, [](const TimeSeriesImportResult &) {}, &error);
        QCOMPARE(calls, 1);
    }
    /** @brief Discover the optional preview-layer lookup and refuse unknown/stopped sessions. */
    void previewLayerCapabilityTargetsReadySession()
    {
        ExtensionStateRegistry registry;
        QObject owner;
        const auto id = registry.registerSession(&owner, {QUuid::createUuid(), "Preview model"});
        registry.finishLoad(id, registry.beginLoad(id), true);
        GuiExtensionHost service("org.openswmm.preview-service", ExtensionManager::buildManifest(),
                                 &window, mdi, {}, settings.get(), nullptr, &registry);
        auto *capability = qobject_cast<IPreviewLayers *>(service.lifetime());
        QVERIFY(capability);
        QList<qint64> fids{99};
        QVERIFY(capability->previewLayer(id, &fids).isNull());
        QVERIFY(fids.isEmpty());
        const auto attachment = QUuid::createUuid();
        int calls = 0;
        service.setPreviewLayers([&](const QUuid &session, QList<qint64> *out) {
            ++calls;
            if (out)
                *out = {7, 3};
            return session == id ? attachment : QUuid{};
        });
        QCOMPARE(capability->previewLayer(id, &fids), attachment);
        QCOMPARE(fids, (QList<qint64>{7, 3}));
        QCOMPARE(capability->previewLayer(id), attachment);
        QVERIFY(capability->previewLayer(QUuid::createUuid(), &fids).isNull());
        QVERIFY(fids.isEmpty());
        QCOMPARE(calls, 2);
        service.prepareShutdown();
        QVERIFY(capability->previewLayer(id, &fids).isNull());
        QCOMPARE(calls, 2);
    }
    void runtimeIdentityOverridesBuildMetadata()
    {
        ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
        manager.setEngineRuntimeAbiTag("runtime-engine-identity");
        QCOMPARE(manager.manifest().engineAbiTag, "runtime-engine-identity");
        QString warning;
        const auto built = ExtensionManager::buildManifest();
        QVERIFY(ExtensionManager::compatibilityError(manager.manifest(), built, true)
                    .contains("engineAbiTag"));
        QVERIFY(ExtensionManager::compatibilityError(manager.manifest(), built, false, &warning)
                    .isEmpty());
        QVERIFY(!warning.isEmpty());
        manager.start([this](const QString &id) { return host(id); }, true);
        manager.setEngineRuntimeAbiTag("later-identity");
        QCOMPARE(manager.manifest().engineAbiTag, "runtime-engine-identity");
    }
    void discoverWithoutLoading()
    {
        ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
        manager.addDirectory(SDK_CONFORMANCE_DIRECTORY);
        QCOMPARE(manager.records().size(), 1);
        QVERIFY(!settings->contains("extensions/org.openswmm.conformance/initialized"));
        QVERIFY(!manager.records().first().loaded);
    }
    /** @brief Public registrations allow multiple own tabs and identical local IDs in other plugins. */
    void dynamicRibbonRegistration()
    {
        QMainWindow main;
        auto *area = new QMdiArea(&main);
        main.setCentralWidget(area);
        openswmmvis::ui::CompactToolbarController controller(&main);
        auto *home = new QToolBar("Home", &main);
        controller.addTab("home", "Home", {home});
        controller.finalize();
        const auto makeHost = [&](const QString &pluginId) {
            ExtensionUiBridge bridge;
            bridge.addTab = [&](const RibbonTabSpec &tab,
                                const QHash<QString, QPointer<QAction>> &actions) {
                auto *bar = new QToolBar(tab.title, &main);
                bar->setObjectName(tab.id);
                for (const auto &group : tab.groups)
                    for (const auto &id : group.actionIds)
                        bar->addAction(actions.value(id));
                controller.addTab(tab.id, tab.title, {bar}, tab.contextual);
                return controller.tabIds().contains(tab.id);
            };
            bridge.removeTab = [&](const QString &id) {
                const auto bars = controller.toolbarsForTab(id);
                controller.removeTab(id);
                qDeleteAll(bars);
            };
            return std::make_unique<GuiExtensionHost>(pluginId, ExtensionManager::buildManifest(),
                                                      &main, area, std::move(bridge),
                                                      settings.get());
        };
        auto first = makeHost("org.test.first");
        auto second = makeHost("org.test.second");
        auto *firstAction = new QAction("First action", first->lifetime());
        auto *secondAction = new QAction("Second action", second->lifetime());
        QVERIFY(first->ui()->registerAction("open", firstAction));
        QVERIFY(second->ui()->registerAction("open", secondAction));
        QVERIFY(
            first->ui()->registerRibbonTab({"data", "First data", false, {{"Tools", {"open"}}}}));
        QVERIFY(
            first->ui()->registerRibbonTab({"extra", "First extra", false, {{"Tools", {"open"}}}}));
        QVERIFY(
            second->ui()->registerRibbonTab({"data", "Second data", false, {{"Tools", {"open"}}}}));
        QVERIFY(
            !first->ui()->registerRibbonTab({"data", "Duplicate", false, {{"Tools", {"open"}}}}));
        QCOMPARE(controller.tabIds(),
                 QStringList({"home", "ext.org.test.first.data", "ext.org.test.first.extra",
                              "ext.org.test.second.data"}));
        controller.setCurrentTab("ext.org.test.first.data");
        QVERIFY(!controller.toolbarsForTab("ext.org.test.first.data").first()->isHidden());
        QVERIFY(controller.toolbarsForTab("ext.org.test.first.extra").first()->isHidden());
        QVERIFY(controller.toolbarsForTab("ext.org.test.second.data").first()->isHidden());
        first->ui()->unregisterRibbonTab("data");
        QVERIFY(!controller.tabIds().contains("ext.org.test.first.data"));
        QVERIFY(controller.tabIds().contains("ext.org.test.first.extra"));
        QVERIFY(controller.tabIds().contains("ext.org.test.second.data"));
        first.reset();
        QCOMPARE(controller.tabIds(), QStringList({"home", "ext.org.test.second.data"}));
        controller.setCurrentTab("ext.org.test.second.data");
        QVERIFY(!controller.toolbarsForTab("ext.org.test.second.data").first()->isHidden());
        second.reset();
        QCOMPARE(controller.tabIds(), QStringList{"home"});
    }
    void pendingViewsRoundTripAndCleanup()
    {
        struct Factory : IDocumentViewFactory {
            QString kind() const override { return "document"; }
            bool accepts(IModelInstance *) const override { return true; }
            QWidget *create(IModelInstance *, ExtensionHost *) override
            {
                return new QLabel("view");
            }
            QJsonObject saveState(QWidget *view) const override
            {
                return {{"answer", view->property("answer").toInt()}};
            }
            void restoreState(QWidget *view, const QJsonObject &state) override
            {
                view->setProperty("answer", state["answer"].toInt());
            }
        } factory;
        auto h = host("views");
        const QJsonArray state{
            QJsonObject{{"kind", "ext.views.document"}, {"state", QJsonObject{{"answer", 42}}}}};
        h->restoreViews(nullptr, state);
        QCOMPARE(h->saveViews(nullptr), state);
        QVERIFY(h->registerDocumentViewFactory(&factory));
        QCOMPARE(mdi->subWindowList().size(), 1);
        QCOMPARE(h->saveViews(nullptr), state);
        h->unregisterDocumentViewFactory("document");
        QCOMPARE(mdi->subWindowList().size(), 0);
    }
    void documentTabIconFollowsTheView()
    {
        // A view that sets its window icon gives its tab that icon; one that does not gets the
        // application's document icon (ExtensionUiBridge::documentIcon), never the window's.
        struct Factory : IDocumentViewFactory {
            QIcon icon;
            QString kind() const override { return "document"; }
            bool accepts(IModelInstance *) const override { return true; }
            QWidget *create(IModelInstance *, ExtensionHost *) override
            {
                auto *view = new QLabel("view");
                if (!icon.isNull())
                    view->setWindowIcon(icon);
                return view;
            }
            QJsonObject saveState(QWidget *) const override { return {}; }
            void restoreState(QWidget *, const QJsonObject &) override {}
        } factory;
        QPixmap red(16, 16), blue(16, 16);
        red.fill(Qt::red);
        blue.fill(Qt::blue);
        const QIcon own(red), fallback(blue);
        ExtensionUiBridge bridge;
        bridge.addTab = [](const RibbonTabSpec &, const QHash<QString, QPointer<QAction>> &) {
            return true;
        };
        bridge.removeTab = [](const QString &) {};
        bridge.documentIcon = [fallback] { return fallback; };
        GuiExtensionHost h("icons", ExtensionManager::buildManifest(), &window, mdi,
                           std::move(bridge), settings.get());
        QVERIFY(h.registerDocumentViewFactory(&factory));
        const auto subOf = [](QWidget *view) {
            return view ? qobject_cast<QMdiSubWindow *>(view->parentWidget()) : nullptr;
        };
        auto *plain = subOf(h.openDocumentView("document", nullptr));
        QVERIFY(plain);
        QCOMPARE(plain->windowIcon().cacheKey(), fallback.cacheKey());
        factory.icon = own;
        auto *iconic = subOf(h.openDocumentView("document", nullptr));
        QVERIFY(iconic);
        QCOMPARE(iconic->windowIcon().cacheKey(), own.cacheKey());
        h.unregisterDocumentViewFactory("document");
        QCOMPARE(mdi->subWindowList().size(), 0);
    }
    void loadAndShutdown()
    {
        ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
        manager.addDirectory(SDK_CONFORMANCE_DIRECTORY);
        manager.start([this](const QString &id) { return host(id); });
        QVERIFY(manager.records().first().loaded);
        QVERIFY(settings->value("extensions/org.openswmm.conformance/initialized").toBool());
        QVERIFY(window.findChild<QDockWidget *>("ext.org.openswmm.conformance.conformanceDock"));
        auto *state = window.statusBar()->findChild<QLabel *>("ext.org.openswmm.conformance.state");
        QVERIFY(state);
        QCOMPARE(state->text(), QString("SDK conformance"));
        manager.setEnabled("org.openswmm.conformance", false);
        QVERIFY(manager.records().first().loaded);
        QVERIFY(manager.records().first().state.contains("restart", Qt::CaseInsensitive));
        manager.shutdown();
        QVERIFY(!window.findChild<QDockWidget *>("ext.org.openswmm.conformance.conformanceDock"));
        QVERIFY(!window.statusBar()->findChild<QLabel *>("ext.org.openswmm.conformance.state"));
    }
    void failedInitializationCleansContributions()
    {
        ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
        manager.addDirectory(SDK_FAILED_DIRECTORY);
        manager.start([this](const QString &id) { return host(id); });
        QVERIFY(!manager.records().first().loaded);
        QCOMPARE(manager.records().first().error, "Intentional initialization failure");
        QVERIFY(!window.findChild<QDockWidget *>("ext.org.openswmm.failed.conformanceDock"));
        QVERIFY(!window.statusBar()->findChild<QLabel *>("ext.org.openswmm.failed.state"));
        QVERIFY(!settings->contains("extensions/loading"));
    }
    void safeModeAndCrashRecovery()
    {
        settings->setValue("extensions/loading", "org.openswmm.conformance");
        ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
        manager.addDirectory(SDK_CONFORMANCE_DIRECTORY);
        manager.start([this](const QString &id) { return host(id); }, true);
        QVERIFY(!manager.records().first().loaded);
        QVERIFY(!manager.records().first().enabled);
        QVERIFY(!manager.records().first().warning.isEmpty());
        QVERIFY(!settings->contains("extensions/org.openswmm.conformance/initialized"));
    }
    void isolatedSettings()
    {
        auto a = host("one"), b = host("two");
        QStringList changed;
        a->observe(this, [&](const QString &event, const QVariantMap &data) {
            if (event == "settingsChanged")
                changed.append(data.value("key").toString());
        });
        a->setValue("color", "red");
        QCOMPARE(a->value("color").toString(), "red");
        QVERIFY(!b->value("color").isValid());
        a->setValue("../two/color", "blue");
        QVERIFY(!b->value("color").isValid());
        QCOMPARE(a->keys(), QStringList{"color"});
        a->remove("color");
        QVERIFY(!a->value("color").isValid());
        QCOMPARE(changed, QStringList({"color", "color"}));
        a->setValue("group/item", 1);
        a->remove("group");
        QVERIFY(!a->value("group/item").isValid());
        QCOMPARE(changed, QStringList({"color", "color", "group/item", "group"}));
        a->remove("../two/color");
        a->remove({});
        QCOMPARE(changed.size(), 4);
    }
    void observersDeliverSynchronouslyAndFollowLifetimes()
    {
        auto h = host("events");
        auto receiver = std::make_unique<QObject>();
        int calls = 0;
        QString eventName;
        QVariantMap metadata;
        QThread *deliveryThread = nullptr;
        const auto handler = [&](const QString &event, const QVariantMap &data) {
            ++calls;
            eventName = event;
            metadata = data;
            deliveryThread = QThread::currentThread();
        };
        auto connection = h->observe(receiver.get(), handler);
        QVERIFY(connection);
        const QUuid id = QUuid::createUuid();
        h->notify("instanceOpened", {{"id", id}});
        QCOMPARE(calls, 1); // No event-loop turn is needed for GUI-thread observers.
        QCOMPARE(eventName, "instanceOpened");
        QCOMPARE(metadata.value("id").toUuid(), id);
        QCOMPARE(deliveryThread, thread());
        QVERIFY(QObject::disconnect(connection));
        h->notify("instanceClosed", {{"id", id}});
        QCOMPARE(calls, 1);
        QVERIFY(h->observe(receiver.get(), handler));
        receiver.reset();
        h->notify("instanceClosed", {{"id", id}});
        QCOMPARE(calls, 1);
        QVERIFY(h->observe(this, handler));
        QMetaObject::invokeMethod(
            h.get(), [owner = h.get()]() { owner->notify("pending"); }, Qt::QueuedConnection);
        h.reset();
        QCoreApplication::processEvents();
        QCOMPARE(calls, 1);
    }
    void observersRejectInvalidAndOffThreadRegistration()
    {
        auto h = host("event-threads");
        std::atomic<int> calls{0};
        const auto handler = [&](const QString &, const QVariantMap &) { ++calls; };
        QVERIFY(!h->observe(nullptr, handler));
        QVERIFY(!h->observe(this, {}));
        QVERIFY(h->observe(this, handler));
        QThread worker;
        QObject receiver;
        auto *guiThread = thread();
        receiver.moveToThread(&worker);
        const bool workerContextAccepted = bool(h->observe(&receiver, handler));
        worker.start();
        bool workerRegistrationAccepted = true;
        QMetaObject::invokeMethod(
            &receiver,
            [&]() {
                workerRegistrationAccepted = bool(h->observe(this, handler));
                h->notify("off-thread");
                receiver.moveToThread(guiThread);
            },
            Qt::BlockingQueuedConnection);
        worker.quit();
        worker.wait();
        QVERIFY(!workerContextAccepted);
        QVERIFY(!workerRegistrationAccepted);
        QCOMPARE(receiver.thread(), guiThread);
        QCOMPARE(calls.load(), 0);
        h->notify("gui-thread");
        QCOMPARE(calls.load(), 1);
    }
    void observersSuppressMovedContexts()
    {
        auto h = host("event-moved-context");
        QThread worker;
        QObject receiver;
        int calls = 0;
        QVERIFY(h->observe(&receiver, [&](const QString &, const QVariantMap &) { ++calls; }));
        auto *guiThread = thread();
        receiver.moveToThread(&worker);
        worker.start();
        h->notify("moved-context");
        QMetaObject::invokeMethod(
            &receiver, [&]() { receiver.moveToThread(guiThread); }, Qt::BlockingQueuedConnection);
        worker.quit();
        worker.wait();
        QCOMPARE(calls, 0);
        QCOMPARE(receiver.thread(), guiThread);
    }
    void observersStopImmediatelyAtShutdown()
    {
        auto h = host("event-shutdown");
        int calls = 0;
        QVERIFY(h->observe(this, [&](const QString &, const QVariantMap &) {
            ++calls;
            h->prepareShutdown();
        }));
        QVERIFY(h->observe(this, [&](const QString &, const QVariantMap &) { ++calls; }));
        // Exercise the delivery guard independently of notify(), including already-posted signals.
        QMetaObject::invokeMethod(
            h.get(), [owner = h.get()]() { owner->eventOccurred("queued-before-shutdown", {}); },
            Qt::QueuedConnection);
        h->notify("begin-shutdown");
        QCOMPARE(calls, 1); // Later observers in this same emission are suppressed.
        h->notify("after-shutdown");
        h->eventOccurred("direct-after-shutdown", {});
        QCoreApplication::processEvents();
        QCOMPARE(calls, 1);
        QVERIFY(!h->observe(this, [&](const QString &, const QVariantMap &) { ++calls; }));
    }
    void observerExceptionsDoNotStopOtherObservers()
    {
        auto h = host("event-exceptions");
        int calls = 0;
        QVERIFY(h->observe(this, [](const QString &, const QVariantMap &) {
            throw std::runtime_error("observer failure");
        }));
        QVERIFY(h->observe(this, [](const QString &, const QVariantMap &) { throw 42; }));
        QVERIFY(h->observe(this, [&](const QString &, const QVariantMap &) { ++calls; }));
        QTest::ignoreMessage(
            QtWarningMsg,
            "Extension observer event-exceptions failed for changed : observer failure");
        QTest::ignoreMessage(
            QtWarningMsg,
            "Extension observer event-exceptions failed for changed : unknown exception");
        h->notify("changed");
        QCOMPARE(calls, 1);
    }
    void observerMayDestroyHostBeforeThrowing()
    {
        auto h = host("event-destroy");
        QVERIFY(h->observe(this, [&](const QString &, const QVariantMap &) {
            h.reset();
            throw std::runtime_error("destroyed host");
        }));
        QTest::ignoreMessage(
            QtWarningMsg, "Extension observer event-destroy failed for changed : destroyed host");
        h->notify("changed");
        QVERIFY(!h);
    }
    void networkPolicyRefusesWithoutIo()
    {
        auto h = host("network");
        QVERIFY(h->network()->allowed(QUrl("https://api.waterdata.usgs.gov/")));
        QVERIFY(!h->network()->allowed(QUrl("http://api.waterdata.usgs.gov/")));
        QVERIFY(!h->network()->allowed(QUrl("https://user:password@example.org/")));
        settings->setValue("extensions/network/allowedHosts", QStringList{"*.usgs.gov"});
        QVERIFY(h->network()->allowed(QUrl("https://api.waterdata.usgs.gov/")));
        QVERIFY(!h->network()->allowed(QUrl("https://usgs.gov.evil.example/")));
        settings->setValue("extensions/network/offline", true);
        QVERIFY(!h->network()->allowed(QUrl("https://api.waterdata.usgs.gov/")));
        auto *reply =
            h->network()->shared()->get(QNetworkRequest(QUrl("https://api.waterdata.usgs.gov/")));
        QSignalSpy finished(reply, &QNetworkReply::finished);
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(reply->error(), QNetworkReply::ContentAccessDenied);
        reply->deleteLater();
    }
    void processNetworkSettingsForAUrl()
    {
        auto h = host("process-network");
        auto *process = qobject_cast<OpenSWMM::Sdk::IProcessNetworkSettings *>(h->lifetime());
        QVERIFY(process);
        const auto proxyBefore = QNetworkProxy::applicationProxy();
        const bool systemBefore = QNetworkProxyFactory::usesSystemConfiguration();
        const auto restore = qScopeGuard([&] {
            QNetworkProxy::setApplicationProxy(proxyBefore);
            QNetworkProxyFactory::setUseSystemConfiguration(systemBefore);
        });
        const QUrl index("https://pypi.org/simple/");
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        auto values = process->processNetworkSettings(index);
        QVERIFY(!values.offline);
        QVERIFY(values.proxy.isEmpty());
        // Qt's own proxy for the URL, as plain text a child process can use; never credentials.
        QNetworkProxy::setApplicationProxy(
            QNetworkProxy(QNetworkProxy::HttpProxy, "proxy.example", 3128, "user", "secret"));
        QCOMPARE(process->processNetworkSettings(index).proxy,
                 QString("http://proxy.example:3128"));
        QNetworkProxy::setApplicationProxy(
            QNetworkProxy(QNetworkProxy::Socks5Proxy, "::1", 1080, "user", "secret"));
        QCOMPARE(process->processNetworkSettings(index).proxy, QString("socks5://[::1]:1080"));
        settings->setValue("extensions/network/offline", true);
        values = process->processNetworkSettings(index);
        QVERIFY(values.offline);
        QCOMPARE(values.proxy, QString("socks5://[::1]:1080"));
    }
    void statusBarItemsAreQualifiedLiteralAndOwned()
    {
        // A window of its own, shown, with one application widget already in its status bar.
        QMainWindow main;
        auto *area = new QMdiArea(&main);
        main.setCentralWidget(area);
        auto *engine = new QLabel("Engine", main.statusBar());
        main.statusBar()->addPermanentWidget(engine);
        const auto make = [&](const QString &id) {
            ExtensionUiBridge bridge;
            bridge.addTab = [](const RibbonTabSpec &, const QHash<QString, QPointer<QAction>> &) {
                return true;
            };
            bridge.removeTab = [](const QString &) {};
            return std::make_unique<GuiExtensionHost>(id, ExtensionManager::buildManifest(), &main,
                                                      area, std::move(bridge), settings.get());
        };
        auto python = make("org.example.python");
        auto *items = qobject_cast<IStatusBarItems *>(python->lifetime());
        QVERIFY(items);
        QVERIFY(items->setStatusBarItem("environment", "Python 3.13 · environment hydro",
                                        "Python started in hydro."));
        const QPointer<QLabel> label =
            main.statusBar()->findChild<QLabel *>("ext.org.example.python.environment");
        QVERIFY(label);
        QCOMPARE(label->text(), QString("Python 3.13 · environment hydro"));
        QCOMPARE(label->toolTip(), QString("Python started in hydro."));
        QCOMPARE(label->textFormat(), Qt::PlainText);

        // Before the application's own permanent widgets, as the first item on the right.
        main.resize(900, 400);
        main.show();
        QVERIFY(QTest::qWaitForWindowExposed(&main));
        QVERIFY(label->isVisible());
        QVERIFY(label->mapTo(main.statusBar(), QPoint()).x() < engine->x());

        // Updated in place; the text stays literal and an empty tooltip clears it.
        QVERIFY(items->setStatusBarItem("environment", "<b>Python 3.13</b> · environment base"));
        QCOMPARE(main.statusBar()->findChild<QLabel *>("ext.org.example.python.environment"),
                 label.data());
        QCOMPARE(label->text(), QString("<b>Python 3.13</b> · environment base"));
        QCOMPARE(label->textFormat(), Qt::PlainText);
        QVERIFY(label->toolTip().isEmpty());
        QVERIFY(items->setStatusBarItem("environment", label->text(), "<i>restart</i> needed"));
        QVERIFY(label->toolTip().contains("&lt;i&gt;restart&lt;/i&gt; needed"));

        QVERIFY(!items->setStatusBarItem("", "No id"));
        QVERIFY(!items->setStatusBarItem("blank", "   "));
        QVERIFY(!main.statusBar()->findChild<QLabel *>("ext.org.example.python.blank"));
        QVERIFY(!items->removeStatusBarItem("missing"));
        bool offThread = true;
        std::unique_ptr<QThread> worker(QThread::create(
            [&] { offThread = items->setStatusBarItem("worker", "From a worker"); }));
        worker->start();
        QVERIFY(worker->wait(5000));
        QVERIFY(!offThread);
        QVERIFY(!main.statusBar()->findChild<QLabel *>("ext.org.example.python.worker"));

        // Another extension's item with the same local id is its own.
        auto other = make("org.example.other");
        auto *otherItems = qobject_cast<IStatusBarItems *>(other->lifetime());
        QVERIFY(otherItems->setStatusBarItem("environment", "Other"));
        QVERIFY(main.statusBar()->findChild<QLabel *>("ext.org.example.other.environment"));
        QCOMPARE(label->text(), QString("<b>Python 3.13</b> · environment base"));

        QVERIFY(items->removeStatusBarItem("environment"));
        QVERIFY(!label);
        QVERIFY(!items->removeStatusBarItem("environment"));
        QVERIFY(main.statusBar()->findChild<QLabel *>("ext.org.example.other.environment"));

        // An extension's end takes its items away; an empty row is hidden.
        QVERIFY(items->setStatusBarItem("again", "Again"));
        other.reset();
        QVERIFY(!main.statusBar()->findChild<QLabel *>("ext.org.example.other.environment"));
        python.reset();
        QVERIFY(!main.statusBar()->findChild<QLabel *>("ext.org.example.python.again"));
        auto *row = main.statusBar()->findChild<QWidget *>("extensionStatusBarItems");
        QVERIFY(row);
        QVERIFY(row->isHidden());
    }
    void statusBarItemsGiveWayFirst()
    {
        // The application's widgets: a caption, a field held at 320 px and a chip at the end.
        QMainWindow main;
        auto *area = new QMdiArea(&main);
        main.setCentralWidget(area);
        auto *bar = main.statusBar();
        auto *caption = new QLabel("Coordinates", bar);
        auto *field = new QLineEdit("0,0", bar);
        field->setMinimumWidth(320);
        auto *chip = new QToolButton(bar);
        chip->setText("EPSG:4326 (view EPSG:3857)");
        bar->addPermanentWidget(caption);
        bar->addPermanentWidget(field);
        bar->addPermanentWidget(chip);
        main.resize(1200, 400);
        main.show();
        QVERIFY(QTest::qWaitForWindowExposed(&main));
        const int appWidth = bar->sizeHint().width();

        ExtensionUiBridge bridge;
        bridge.addTab = [](const RibbonTabSpec &, const QHash<QString, QPointer<QAction>> &) {
            return true;
        };
        bridge.removeTab = [](const QString &) {};
        GuiExtensionHost python("org.example.python", ExtensionManager::buildManifest(), &main,
                                area, std::move(bridge), settings.get());
        auto *items = qobject_cast<IStatusBarItems *>(python.lifetime());
        QVERIFY(items);
        const QString text("Python 3.13 · environment a-long-environment-name");
        QVERIFY(items->setStatusBarItem("python", text));
        auto *label = bar->findChild<QLabel *>("ext.org.example.python.python");
        QVERIFY(label);
        QTRY_VERIFY(label->isVisible() && label->width() > 0); // once the bar lays it out

        // Room for the application's widgets and 60 px more: the item shrinks, they keep theirs.
        main.resize(appWidth + 60, 400);
        QTRY_COMPARE(main.width(), appWidth + 60);
        QTRY_VERIFY(label->width() < label->sizeHint().width());
        QVERIFY(label->width() > 0);
        QVERIFY(caption->width() >= caption->sizeHint().width());
        QVERIFY(field->width() >= 320);
        QVERIFY(chip->width() >= chip->sizeHint().width());
        QVERIFY(label->mapTo(bar, QPoint(label->width(), 0)).x() <= caption->x());
        QVERIFY(caption->geometry().right() < field->x());
        QVERIFY(field->geometry().right() < chip->x());
        QVERIFY(chip->geometry().right() < bar->width());

        // The shortened item reads as the start of its text and an ellipsis. Text that is only
        // cut off draws differently, so the comparison holds only when the item draws text.
        const auto drawn = [&](const QString &shown) {
            QWidget holder;
            auto *reference = new QLabel(shown, &holder);
            reference->setFont(label->font());
            reference->setPalette(label->palette());
            reference->resize(label->size());
            return reference->grab().toImage();
        };
        const auto shortened =
            label->fontMetrics().elidedText(text, Qt::ElideRight, label->contentsRect().width());
        QVERIFY(shortened.endsWith(QChar(0x2026)));
        QVERIFY(drawn(shortened) != drawn(text));
        QCOMPARE(label->grab().toImage(), drawn(shortened));

        // With room, the whole text again.
        main.resize(appWidth + label->sizeHint().width() + 100, 400);
        QTRY_VERIFY(label->width() >= label->sizeHint().width());
        QCOMPARE(label->grab().toImage(), drawn(text));
    }
    void jobsCancelAndReportExceptions()
    {
        auto h = host("jobs");
        std::atomic<bool> started{false};
        bool done = false, success = true;
        auto *job = h->runJob(
            "cancel",
            [&](IJobContext &context) {
                started = true;
                while (!context.isCancelled())
                    QThread::msleep(1);
            },
            [&](bool ok, const QString &) {
                done = true;
                success = ok;
            });
        QTRY_VERIFY(started.load());
        job->cancel();
        QTRY_VERIFY_WITH_TIMEOUT(done, 1000);
        QVERIFY(!success);
        QVERIFY(job->isFinished());
        done = false;
        QString error;
        h->runJob(
            "failure", [](IJobContext &) { throw std::runtime_error("job error"); },
            [&](bool ok, const QString &message) {
                success = ok;
                error = message;
                done = true;
            });
        QTRY_VERIFY(done);
        QVERIFY(!success);
        QCOMPARE(error, "job error");
    }
    void successfulJobRemainsSuccessfulWhenProgressCloses()
    {
        auto h = host("job-success");
        bool done = false, success = false;
        auto *job = h->runJob(
            "success", [](IJobContext &context) { context.setProgress(1.); },
            [&](bool ok, const QString &error) {
                success = ok && error.isEmpty();
                done = true;
            });
        QVERIFY(job);
        QTRY_VERIFY(done);
        QVERIFY(success);
        QVERIFY(job->isFinished());
    }
    void computedAttributeLifecycle()
    {
        struct Provider : QObject, IComputedAttributeProvider {
            QObject *layer = nullptr;
            bool invalid = false, throws = false, recurse = false;
            mutable int evaluations = 0;
            QVector<OpenSWMM::Render::AttributeField>
            fields(OpenSWMMVis::SwmmCategory category) const override
            {
                if (category != OpenSWMMVis::CatJunctions)
                    return {};
                return {{invalid ? "bad.field" : "twice", "Twice the input", QMetaType::Double,
                         false, "m"}};
            }
            QVariant value(OpenSWMMVis::SwmmCategory category, const QString &name, const QString &,
                           const QVariantMap &base) const override
            {
                ++evaluations;
                if (throws)
                    throw std::runtime_error("calculation failed");
                if (recurse)
                    return extensionAttributeValues(layer, category, name, base)
                               .value("input")
                               .toDouble() *
                           2;
                return base.value("input").toDouble() * 2;
            }
        };
        int schemaChanges = 0, valueChanges = 0;
        QObject layer;
        auto provider = std::make_unique<Provider>();
        provider->layer = &layer;
        const auto changed = [&](bool schema) { schema ? ++schemaChanges : ++valueChanges; };
        QString error;
        const QString id = "ext.tests.derived";
        QVERIFY(registerExtensionAttributes(&layer, id, provider.get(), provider.get(), changed,
                                            &error));
        QCOMPARE(schemaChanges, 1);
        QVERIFY(!registerExtensionAttributes(&layer, id, provider.get(), provider.get(), changed,
                                             &error));
        const auto fields = extensionAttributeFields(&layer, OpenSWMMVis::CatJunctions);
        QCOMPARE(fields.size(), 1);
        QCOMPARE(fields.first().name, id + ".twice");
        const QVariantMap base{{"input", 3.}, {"name", "J1"}};
        auto values = extensionAttributeValues(&layer, OpenSWMMVis::CatJunctions, "J1", base);
        QCOMPARE(values.value(id + ".twice").toDouble(), 6.);
        QCOMPARE(values.value("input").toDouble(), 3.);
        provider->recurse = true;
        QCOMPARE(extensionAttributeValues(&layer, OpenSWMMVis::CatJunctions, "J1", base)
                     .value(id + ".twice")
                     .toDouble(),
                 6.);
        provider->invalid = true;
        QVERIFY(!registerExtensionAttributes(&layer, "ext.tests.invalid", provider.get(),
                                             provider.get(), changed, &error));
        QCOMPARE(extensionAttributeFields(&layer, OpenSWMMVis::CatJunctions).size(), 1);
        provider->throws = true;
        QVERIFY(!extensionAttributeValues(&layer, OpenSWMMVis::CatJunctions, "J1", base)
                     .contains(id + ".twice"));
        const int attempts = provider->evaluations;
        extensionAttributeValues(&layer, OpenSWMMVis::CatJunctions, "J1", base);
        QCOMPARE(provider->evaluations, attempts);
        provider->throws = false;
        refreshExtensionAttributes(&layer, id);
        QCOMPARE(valueChanges, 1);
        QCOMPARE(extensionAttributeValues(&layer, OpenSWMMVis::CatJunctions, "J1", base)
                     .value(id + ".twice")
                     .toDouble(),
                 6.);
        provider.reset();
        QCOMPARE(schemaChanges, 2);
        QVERIFY(extensionAttributeFields(&layer, OpenSWMMVis::CatJunctions).isEmpty());
        QCOMPARE(extensionAttributeValues(&layer, OpenSWMMVis::CatJunctions, "J1", base), base);
    }
    void consoleSourceNavigation()
    {
        auto h = host("console");
        auto context = std::make_unique<QObject>();
        QString path;
        int line = 0, calls = 0;
        h->setLocationHandler(context.get(), [&](const QString &source, int number) {
            path = source;
            line = number;
            ++calls;
        });
        h->appendLocation("error", "<b>literal output</b>\ntrace detail", "/project/a script.py",
                          42);
        auto *output = window.findChild<QPlainTextEdit *>("ext.console.output");
        QVERIFY(output);
        QVERIFY(output->toPlainText().contains("<b>literal output</b>"));
        window.resize(800, 500);
        window.show();
        QCoreApplication::processEvents();
        auto cursor = output->textCursor();
        cursor.movePosition(QTextCursor::End);
        output->setTextCursor(cursor);
        output->ensureCursorVisible();
        QVERIFY(cursor.block().userData());
        const auto point = output->cursorRect(cursor).center();
        QTest::mouseDClick(output->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(calls, 1);
        QCOMPARE(path, "/project/a script.py");
        QCOMPARE(line, 42);
        context.reset();
        QTest::mouseDClick(output->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(calls, 1);
        h->setLocationHandler(&window, [&](const QString &, int) { ++calls; });
        h->prepareShutdown();
        QTest::mouseDClick(output->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(calls, 1);
        h->clear();
        QVERIFY(output->toPlainText().isEmpty());
        window.hide();
    }
    void installedSdkPlugin()
    {
        const auto directory = qEnvironmentVariable("SDK_EXTERNAL_PLUGIN_DIR");
        if (directory.isEmpty())
            QSKIP(
                "Set SDK_EXTERNAL_PLUGIN_DIR to test an independently built installed-SDK plugin.");
        ExtensionManager manager(ExtensionManager::buildManifest(), settings.get());
        manager.addDirectory(directory);
        manager.start([this](const QString &id) { return host(id); });
        QCOMPARE(manager.records().size(), 1);
        QVERIFY2(manager.records().first().loaded, qPrintable(manager.records().first().error));
        QVERIFY(window.findChild<QDockWidget *>("ext.org.openswmm.example.panel"));
    }
};
QTEST_MAIN(GuiExtensionsTest)
#include "test_extensions.moc"
