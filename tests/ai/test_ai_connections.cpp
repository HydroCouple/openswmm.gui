/**
 * @file test_ai_connections.cpp
 * @brief Connection checks and storage, secrets kept apart, and the event stream reader.
 * @details Settings are written to tests/output/ai for review. Nothing uses the network.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ai/aiconnection.h"
#include "ai/credentialstore.h"
#include "ai/sseparser.h"
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QtTest>
using namespace openswmmvis;

class AiConnectionsTest : public QObject
{
    Q_OBJECT
    static AiConnection make(const QString &address)
    {
        AiConnection c;
        c.id = "one";
        c.name = "Office";
        c.address = QUrl(address);
        c.model = "model-x";
        return c;
    }
private slots:
    void initTestCase() { QVERIFY(QDir().mkpath(AI_OUTPUT_DIRECTORY)); }
    void addressRules_data()
    {
        QTest::addColumn<QString>("address");
        QTest::addColumn<bool>("usable");
        QTest::newRow("https") << "https://api.example.com/v1" << true;
        QTest::newRow("http elsewhere") << "http://api.example.com/v1" << false;
        QTest::newRow("http here") << "http://localhost:11434/v1" << true;
        QTest::newRow("http 127") << "http://127.0.0.1:1234/v1" << true;
        QTest::newRow("http ::1") << "http://[::1]:1234/v1" << true;
        QTest::newRow("looks local") << "http://localhost.example.com/v1" << false;
        QTest::newRow("looks like 127") << "http://127.0.0.1.example.com/v1" << false;
        QTest::newRow("password in it") << "https://me:secret@api.example.com/v1" << false;
        QTest::newRow("query") << "https://api.example.com/v1?key=abc" << false;
        QTest::newRow("file") << "file:///etc/hosts" << false;
        QTest::newRow("empty") << "" << false;
    }
    void addressRules()
    {
        QFETCH(QString, address);
        QFETCH(bool, usable);
        QCOMPARE(make(address).problem().isEmpty(), usable);
    }
    void endpointKeepsTheBasePath()
    {
        QCOMPARE(make("https://h.example/v1beta/openai/").endpoint("chat/completions"),
                 QUrl("https://h.example/v1beta/openai/chat/completions"));
        QCOMPARE(make("https://h.example").endpoint("models"), QUrl("https://h.example/models"));
    }
    void settingsHoldNoSecret()
    {
        const QString path = QStringLiteral(AI_OUTPUT_DIRECTORY "/connections.ini");
        QFile::remove(path);
        SessionCredentialStore secrets;
        {
            QSettings settings(path, QSettings::IniFormat);
            AiConnectionStore store(&settings);
            store.save(make("https://api.example.com/v1"));
            secrets.write("one", "TOP-SECRET", [](const QString &error) { QVERIFY(error.isEmpty()); });
            auto other = make("http://localhost:11434/v1");
            other.id = "two";
            other.name = "Local";
            other.format = AiConnection::Format::OpenAiCompatible;
            other.secret = AiConnection::Secret::Environment;
            other.environmentVariable = "MY_KEY";
            store.save(other);
            settings.setValue("ai/connections/three/format", "from-a-later-version");
        }
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(!file.readAll().contains("TOP-SECRET"));
        QSettings settings(path, QSettings::IniFormat);
        AiConnectionStore store(&settings);
        const auto all = store.all();
        QCOMPARE(all.size(), 2); // The unknown format is left alone and not offered.
        QCOMPARE(all[0].name, QString("Local"));
        QCOMPARE(all[0].format, AiConnection::Format::OpenAiCompatible);
        QCOMPARE(all[0].secret, AiConnection::Secret::Environment);
        QCOMPARE(all[0].environmentVariable, QString("MY_KEY"));
        QCOMPARE(all[1].address, QUrl("https://api.example.com/v1"));
        // OpenAI's own server takes its newer format, however the connection was entered.
        auto openAi = make("https://api.openai.com/v1");
        openAi.id = "four";
        openAi.name = "Zed";
        openAi.format = AiConnection::Format::OpenAiCompatible;
        store.save(openAi);
        QCOMPARE(store.all().last().format, AiConnection::Format::OpenAiResponses);
        openAi.address = QUrl("https://gateway.example.com/v1");
        openAi.format = AiConnection::Format::OpenAiResponses;
        store.save(openAi);
        QCOMPARE(store.all().last().format, AiConnection::Format::OpenAiResponses);
        store.remove("four");
        store.remove("two");
        QCOMPARE(store.all().size(), 1);
        QVERIFY(settings.contains("ai/connections/three/format"));
    }
    void eventsSurviveAnyChunking()
    {
        const QByteArray stream = ": keep-alive\r\n\r\nevent: a\r\ndata: {\"x\":1}\r\n\r\n"
                                  "data: first\ndata: second\n\nid: 7\n\ndata:[DONE]";
        for (int size = 1; size <= stream.size(); ++size) {
            SseParser parser;
            QList<SseEvent> events;
            for (int at = 0; at < stream.size(); at += size)
                events += parser.feed(stream.mid(at, size));
            events += parser.finish();
            QCOMPARE(events.size(), 3);
            QCOMPARE(events[0].name, QByteArray("a"));
            QCOMPARE(events[0].data, QByteArray("{\"x\":1}"));
            QCOMPARE(events[1].data, QByteArray("first\nsecond"));
            QCOMPARE(events[1].name, QByteArray());
            QCOMPARE(events[2].data, QByteArray("[DONE]"));
        }
    }
};
QTEST_GUILESS_MAIN(AiConnectionsTest)
#include "test_ai_connections.moc"
