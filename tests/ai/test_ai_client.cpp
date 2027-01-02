/**
 * @file test_ai_client.cpp
 * @brief The three wire formats and the client's rules, against a server on this computer.
 * @details The replies in data/ are built from the providers' documented examples; none was
 * recorded from a live call. Requests are written to tests/output/ai for review.
 * @author Caleb Buahin
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "ai/aiclient.h"
#include "ai/credentialstore.h"
#include "sdk/INetworkPolicy.hpp"
#include "standinserver.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QtTest>
using namespace openswmmvis;
namespace
{
constexpr auto KEY = "test-key-0123456789";
/** @brief The longest wait for the stand-in server; a busy computer can take over 10 s to start. */
constexpr int kPatienceMs = 60000;
/** @brief A policy that refuses every HTTPS address, so a test cannot reach the network. */
class NoNetwork final : public OpenSWMM::Sdk::INetworkPolicy
{
public:
    bool allowed(const QUrl &) const override { return false; }
    QNetworkAccessManager *shared() override { return nullptr; }
};
QByteArray data(const QString &name)
{
    QFile file(QStringLiteral(AI_DATA_DIRECTORY "/") + name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
AiPart text(const QString &value)
{
    AiPart part;
    part.text = value;
    return part;
}
}
class AiClientTest : public QObject
{
    Q_OBJECT
    NoNetwork mPolicy;
    SessionCredentialStore mSecrets;
    std::unique_ptr<QSettings> mSettings;
    std::unique_ptr<AiClient> mClient;
    QString mText, mReasoning;
    QStringList mTools;
    AiReply mReply;

    AiConnection connection(const StandInServer &server, bool anthropic)
    {
        AiConnection c;
        c.id = "one";
        c.format = anthropic ? AiConnection::Format::Anthropic : AiConnection::Format::OpenAiCompatible;
        c.address = QUrl(server.address());
        c.model = "model-x";
        return c;
    }
    static AiRequest ask()
    {
        AiRequest request;
        request.system = "Be brief.";
        request.messages.append({AiMessage::Role::User, {text("What is the peak at O1?")}, {}, {}});
        request.tools.append({"get_results", "Read results.",
                              {{"type", "object"},
                               {"properties", QJsonObject{{"outfall", QJsonObject{{"type", "string"}}}}}}});
        return request;
    }
    /** @brief Send and wait; collects the pieces. */
    bool run(const AiConnection &c, const AiRequest &request)
    {
        mText.clear();
        mReasoning.clear();
        mTools.clear();
        auto *call = mClient->send(c, request);
        connect(call, &AiCall::delta, this, [this](const AiDelta &delta) {
            if (delta.kind == AiDelta::Kind::Text)
                mText += delta.text;
            else if (delta.kind == AiDelta::Kind::Reasoning)
                mReasoning += delta.text;
            else if (delta.kind == AiDelta::Kind::ToolName)
                mTools += delta.text;
        });
        QSignalSpy spy(call, &AiCall::finished);
        if (!spy.wait(kPatienceMs) || spy.size() != 1)
            return false;
        mReply = spy[0][0].value<AiReply>();
        return true;
    }
    static QJsonObject sent(const StandInServer &server, const QString &name)
    {
        const auto document = QJsonDocument::fromJson(server.requests.last().body);
        QFile file(QStringLiteral(AI_OUTPUT_DIRECTORY "/") + name + ".json");
        if (file.open(QIODevice::WriteOnly))
            file.write(document.toJson());
        return document.object();
    }
private slots:
    void initTestCase() { QVERIFY(QDir().mkpath(AI_OUTPUT_DIRECTORY)); }
    void init()
    {
        mSettings = std::make_unique<QSettings>(QStringLiteral(AI_OUTPUT_DIRECTORY "/client.ini"),
                                                QSettings::IniFormat);
        mSettings->clear();
        mSecrets.write("one", KEY, [](const QString &) {});
        mClient = std::make_unique<AiClient>(&mPolicy, mSettings.get(), &mSecrets);
    }
    void toolRoundTrip_data()
    {
        QTest::addColumn<bool>("anthropic");
        QTest::addColumn<bool>("speaks");
        for (const QString name : {"anthropic", "openai", "gemini", "mistral", "ollama", "openrouter"})
            QTest::newRow(qPrintable(name))
                << (name == "anthropic")
                << (name == "anthropic" || name == "openai" || name == "mistral");
    }
    /** Two calls arrive, both are answered, and the provider's own content goes back unchanged. */
    void toolRoundTrip()
    {
        QFETCH(bool, anthropic);
        QFETCH(bool, speaks);
        const QString name = QTest::currentDataTag();
        StandInServer server;
        server.answer = data(name + "_tools.sse");
        QVERIFY(!server.answer.isEmpty());
        const auto c = connection(server, anthropic);
        auto request = ask();
        QVERIFY(run(c, request));
        QVERIFY2(mReply.stop == AiReply::Stop::ToolCalls, qPrintable(mReply.detail));
        const auto &http = server.requests[0];
        QCOMPARE(http.line, anthropic ? QByteArray("POST /v1/messages HTTP/1.1")
                                      : QByteArray("POST /v1/chat/completions HTTP/1.1"));
        QCOMPARE(http.headers.value("authorization"), QByteArray("Bearer ") + KEY);
        QCOMPARE(http.headers.value("anthropic-version"), anthropic ? QByteArray("2026-10-21") : QByteArray());
        QVERIFY(!http.body.contains(KEY));
        const auto calls = mReply.toolCalls();
        QCOMPARE(calls.size(), 2);
        QCOMPARE(calls[0].toolName, QString("get_results"));
        QCOMPARE(calls[0].arguments, (QJsonObject{{"outfall", "O1"}}));
        QCOMPARE(calls[1].toolName, QString("describe_model"));
        QVERIFY(calls[1].arguments.isEmpty() && calls[1].problem.isEmpty());
        QVERIFY(!calls[1].callId.isEmpty() && calls[0].callId != calls[1].callId);
        QCOMPARE(mTools, (QStringList{"get_results", "describe_model"}));
        QCOMPARE(!mText.isEmpty(), speaks);
        if (anthropic) {
            QCOMPARE(mText, QString("Reading both — now."));
            QCOMPARE(mReasoning, QString("Check both."));
            QCOMPARE(mReply.usage.input, 130);
            QCOMPARE(mReply.usage.cached, 100);
            QCOMPARE(mReply.usage.output, 89);
        } else if (name != "ollama") {
            QCOMPARE(mReply.usage.input, 10);
            QCOMPARE(mReply.usage.cached, 4);
        } else {
            QCOMPARE(mReply.usage.input, -1); // This server did not say.
        }

        const auto first = sent(server, name + "_1");
        request.messages.append(mReply.message);
        AiPart good, bad;
        good.kind = bad.kind = AiPart::Kind::ToolResult;
        good.callId = calls[0].callId;
        good.text = "1.2";
        bad.callId = calls[1].callId;
        bad.text = "No model is open.";
        bad.isError = true;
        request.messages.append({AiMessage::Role::User, {good, bad}, {}, {}});
        server.answer = data(anthropic ? "anthropic_text.sse" : "openai_cut.sse")
                        + (anthropic ? "" : "data: [DONE]\n\n");
        QVERIFY(run(c, request));
        QCOMPARE(mReply.stop, AiReply::Stop::Finished);
        const auto second = sent(server, name + "_2");
        const auto before = first["messages"].toArray(), after = second["messages"].toArray();
        for (qsizetype i = 0; i < before.size(); ++i)
            QCOMPARE(after[i], before[i]); // Only appended to.
        QCOMPARE(second["tools"], first["tools"]);
        const auto turn = after[before.size()].toObject();
        QCOMPARE(turn["role"].toString(), QString("assistant"));
        if (anthropic) {
            const auto blocks = turn["content"].toArray();
            QCOMPARE(blocks.size(), 5);
            QCOMPARE(blocks[0].toObject(), (QJsonObject{{"type", "thinking"},
                                                        {"thinking", "Check both."},
                                                        {"signature", "EqQB+/=="}}));
            QCOMPARE(blocks[1].toObject(),
                     (QJsonObject{{"type", "redacted_thinking"}, {"data", "opaque=="}}));
            const auto results = after.last().toObject()["content"].toArray();
            QCOMPARE(results.size(), 2);
            QVERIFY(!results[0].toObject().contains("is_error"));
            QCOMPARE(results[1].toObject()["is_error"].toBool(), true);
        } else {
            const auto echoed = turn["tool_calls"].toArray();
            QCOMPARE(echoed.size(), 2);
            QVERIFY(!echoed[0].toObject().contains("index"));
            QCOMPARE(echoed[0].toObject()["function"].toObject()["arguments"].toString(),
                     QString("{\"outfall\": \"O1\"}"));
            if (name == "gemini")
                QCOMPARE(echoed[0].toObject()["extra_content"].toObject()["google"]
                             .toObject()["thought_signature"].toString(), QString("SIG_A"));
            if (name == "openrouter")
                QCOMPARE(turn["reasoning_details"].toArray()[0].toObject()["data"].toString(),
                         QString("R1"));
            QCOMPARE(after.size(), before.size() + 3);
            QCOMPARE(after.last().toObject()["tool_call_id"].toString(), bad.callId);
            QCOMPARE(after.last().toObject()["content"].toString(), QString("Error: No model is open."));
        }
        // Another connection never receives this provider's own content.
        auto other = c;
        other.id = "two";
        const auto body = QJsonDocument(aiRequestBody(other, request)).toJson();
        for (const char *own : {"EqQB+/==", "opaque==", "SIG_A", "R1"})
            QVERIFY2(!body.contains(own), own);
        QVERIFY(body.contains("get_results"));
    }
    /** As toolRoundTrip(), for OpenAI's own format. */
    void responsesRoundTrip()
    {
        StandInServer server;
        server.answer = data("responses_tools.sse");
        auto c = connection(server, false);
        c.format = AiConnection::Format::OpenAiResponses;
        auto request = ask();
        QVERIFY(run(c, request));
        QVERIFY2(mReply.stop == AiReply::Stop::ToolCalls, qPrintable(mReply.detail));
        const auto &http = server.requests[0];
        QCOMPARE(http.line, QByteArray("POST /v1/responses HTTP/1.1"));
        QCOMPARE(http.headers.value("authorization"), QByteArray("Bearer ") + KEY);
        QVERIFY(!http.body.contains(KEY));
        QCOMPARE(mText, QString("Reading both — now."));
        QCOMPARE(mReasoning, QString("Check both."));
        QCOMPARE(mTools, (QStringList{"get_results", "describe_model"}));
        QCOMPARE(mReply.usage.input, 130);
        QCOMPARE(mReply.usage.cached, 100);
        QCOMPARE(mReply.usage.output, 89);
        const auto calls = mReply.toolCalls();
        QCOMPARE(calls.size(), 2);
        QCOMPARE(calls[0].callId, QString("call_1"));
        QCOMPARE(calls[0].arguments, (QJsonObject{{"outfall", "O1"}}));
        QVERIFY(calls[1].arguments.isEmpty() && calls[1].problem.isEmpty());

        const auto first = sent(server, "responses_1");
        QCOMPARE(first["store"], QJsonValue(false)); // Left out, the provider keeps the reply.
        QCOMPARE(first["include"].toArray(), QJsonArray{"reasoning.encrypted_content"});
        QCOMPARE(first["instructions"].toString(), QString("Be brief."));
        QCOMPARE(first["tools"].toArray()[0].toObject()["strict"], QJsonValue(false));
        for (const char *field : {"temperature", "top_p", "tool_choice", "reasoning",
                                  "max_output_tokens", "previous_response_id"})
            QVERIFY2(!first.contains(QLatin1String(field)), field);

        request.messages.append(mReply.message);
        AiPart good, bad;
        good.kind = bad.kind = AiPart::Kind::ToolResult;
        good.callId = calls[0].callId;
        good.text = "1.2";
        bad.callId = calls[1].callId;
        bad.text = "No model is open.";
        bad.isError = true;
        request.messages.append({AiMessage::Role::User, {good, bad}, {}, {}});
        server.answer = data("responses_text.sse");
        QVERIFY(run(c, request));
        QCOMPARE(mReply.stop, AiReply::Stop::Finished);
        QCOMPARE(mReply.message.parts[0].text, QString("Both peak at 1.2."));
        const auto after = sent(server, "responses_2")["input"].toArray();
        const auto before = first["input"].toArray();
        QCOMPARE(after.size(), before.size() + 6);
        QCOMPARE(after[0], before[0]); // Only appended to.
        // The provider's own items go back in their order, encrypted reasoning and phase included.
        QCOMPARE(after[1].toObject()["encrypted_content"].toString(), QString("ENC_A=="));
        QCOMPARE(after[2].toObject()["phase"].toString(), QString("commentary"));
        QCOMPARE(after[3].toObject()["arguments"].toString(), QString("{\"outfall\": \"O1\"}"));
        QCOMPARE(after[5].toObject(), (QJsonObject{{"type", "function_call_output"},
                                                   {"call_id", "call_1"},
                                                   {"output", "1.2"}}));
        QCOMPARE(after[6].toObject()["output"].toString(), QString("Error: No model is open."));

        // Another connection gets the text and the calls, never this provider's own content.
        for (const auto format : {AiConnection::Format::Anthropic,
                                  AiConnection::Format::OpenAiCompatible,
                                  AiConnection::Format::OpenAiResponses}) {
            auto other = c;
            other.id = "two";
            other.format = format;
            const auto body = QJsonDocument(aiRequestBody(other, request)).toJson();
            QVERIFY(!body.contains("ENC_A") && !body.contains("fc_1"));
            QVERIFY(body.contains("Reading both") && body.contains("get_results"));
        }
        // Nor does this connection, once its address speaks another format.
        for (const auto format : {AiConnection::Format::Anthropic,
                                  AiConnection::Format::OpenAiCompatible}) {
            auto changed = c;
            changed.format = format;
            const auto body = QJsonDocument(aiRequestBody(changed, request)).toJson();
            QVERIFY(!body.contains("ENC_A") && body.contains("get_results"));
        }
    }
    void endings_data()
    {
        QTest::addColumn<bool>("anthropic");
        QTest::addColumn<int>("stop");
        QTest::addColumn<QString>("detail");
        using Stop = AiReply::Stop;
        const auto row = [](const char *name, bool anthropic, Stop stop, const char *detail) {
            QTest::newRow(name) << anthropic << int(stop) << detail;
        };
        row("anthropic_refusal", true, Stop::Refused, "Not allowed.");
        row("anthropic_error", true, Stop::Error, "Overloaded");
        row("anthropic_cut", true, Stop::Error, "cut off");
        row("openrouter_error", false, Stop::Error, "Provider disconnected unexpectedly");
        row("llamacpp_error", false, Stop::Error, "Out of memory");
        row("openai_cut", false, Stop::Error, "cut off");
        row("openai_length", false, Stop::Length, "");
        row("openai_refusal", false, Stop::Refused, "I can't help.");
        row("responses_cut", false, Stop::Error, "cut off");
        row("responses_length", false, Stop::Length, "");
        row("responses_filter", false, Stop::Refused, "");
        row("responses_refusal", false, Stop::Refused, "I can't help.");
        row("responses_failed", false, Stop::Error, "The model failed.");
        row("responses_error", false, Stop::Error, "Too many requests.");
    }
    /** A reply that did not end by asking for tools never yields one to run. */
    void endings()
    {
        QFETCH(bool, anthropic);
        QFETCH(int, stop);
        QFETCH(QString, detail);
        StandInServer server;
        server.answer = data(QString(QTest::currentDataTag()) + ".sse");
        QVERIFY(!server.answer.isEmpty());
        auto c = connection(server, anthropic);
        if (QByteArray(QTest::currentDataTag()).startsWith("responses"))
            c.format = AiConnection::Format::OpenAiResponses;
        QVERIFY(run(c, ask()));
        QCOMPARE(int(mReply.stop), stop);
        QVERIFY2(mReply.detail.contains(detail), qPrintable(mReply.detail));
        QVERIFY(mReply.toolCalls().isEmpty());
    }
    void badArgumentsAreReported()
    {
        StandInServer server;
        server.answer = data("openai_bad_arguments.sse");
        auto c = connection(server, false);
        QVERIFY(run(c, ask()));
        QCOMPARE(mReply.toolCalls().size(), 1);
        QVERIFY(!mReply.toolCalls()[0].problem.isEmpty());
        // What goes back is JSON, or the provider would refuse the conversation.
        QCOMPARE(mReply.message.native.toObject()["tool_calls"].toArray()[0].toObject()["function"]
                     .toObject()["arguments"].toString(), QString("{}"));
        server.answer = data("responses_bad_arguments.sse");
        c.format = AiConnection::Format::OpenAiResponses;
        QVERIFY(run(c, ask()));
        QVERIFY(!mReply.toolCalls()[0].problem.isEmpty());
        QCOMPARE(mReply.message.native.toObject()["output"].toArray()[0].toObject()["arguments"]
                     .toString(), QString("{}"));
    }
    void imagesAndLimits()
    {
        AiPart image;
        image.kind = AiPart::Kind::Image;
        image.image = "PNG";
        image.mimeType = "image/png";
        AiRequest request;
        request.messages.append({AiMessage::Role::User, {text("Look"), image}, {}, {}});
        AiConnection c;
        c.model = "m";
        c.address = QUrl("https://api.anthropic.com/v1");
        auto body = aiRequestBody(c, request);
        QCOMPARE(body["max_tokens"].toInt(), 16000);
        QCOMPARE(body["messages"].toArray()[0].toObject()["content"].toArray()[1].toObject()["source"]
                     .toObject()["data"].toString(), QString("UE5H"));
        c.format = AiConnection::Format::OpenAiCompatible;
        c.address = QUrl("https://openrouter.ai/api/v1");
        body = aiRequestBody(c, request);
        QVERIFY(!body.contains("max_tokens"));
        QVERIFY(body.contains("stream_options"));
        QCOMPARE(body["messages"].toArray()[0].toObject()["content"].toArray()[1].toObject()["image_url"]
                     .toObject()["url"].toString(), QString("data:image/png;base64,UE5H"));
        request.maxOutputTokens = 50;
        QCOMPARE(aiRequestBody(c, request)["max_tokens"].toInt(), 50);
        c.format = AiConnection::Format::OpenAiResponses;
        body = aiRequestBody(c, request);
        QCOMPARE(body["max_output_tokens"].toInt(), 50);
        QCOMPARE(body["input"].toArray()[0].toObject()["content"].toArray()[1].toObject(),
                 (QJsonObject{{"type", "input_image"}, {"image_url", "data:image/png;base64,UE5H"}}));
        c.format = AiConnection::Format::OpenAiCompatible;
        c.address = QUrl("https://api.mistral.ai/v1");
        body = aiRequestBody(c, request);
        QCOMPARE(body["max_tokens"].toInt(), 50);
        QVERIFY(!body.contains("stream_options"));
        for (const char *field : {"temperature", "top_p", "tool_choice", "thinking"})
            QVERIFY(!body.contains(QLatin1String(field)));
    }
    /** An error names the problem and never the key, even when the server repeats it. */
    void errorsHideTheKey()
    {
        StandInServer server;
        server.status = "429 Too Many Requests";
        server.extraHeaders = "Retry-After: 12\r\n";
        server.answer = QByteArray("{\"error\":{\"message\":\"Slow down, ") + KEY + "\"}}";
        QVERIFY(run(connection(server, false), ask()));
        QCOMPARE(mReply.stop, AiReply::Stop::Error);
        QCOMPARE(mReply.httpStatus, 429);
        QCOMPARE(mReply.retryAfterSeconds, 12);
        QVERIFY(mReply.detail.contains("Slow down") && !mReply.detail.contains(KEY));
        QCOMPARE(server.requests.size(), 1);
    }
    /** The key is not carried to wherever a server points. */
    void redirectsAreNotFollowed()
    {
        StandInServer elsewhere, server;
        server.status = "307 Temporary Redirect";
        server.extraHeaders = "Location: " + elsewhere.address().toUtf8() + "/messages\r\n";
        QVERIFY(run(connection(server, true), ask()));
        QCOMPARE(mReply.stop, AiReply::Stop::Error);
        QVERIFY(mReply.detail.contains("redirect"));
        QCOMPARE(elsewhere.requests.size(), 0);
    }
    void nothingIsSentWhenItMayNotBe()
    {
        StandInServer server;
        auto c = connection(server, true);
        mSettings->setValue("extensions/network/offline", true);
        QVERIFY(run(c, ask()));
        QVERIFY(mReply.detail.contains("offline"));
        mSettings->setValue("extensions/network/offline", false);
        c.secret = AiConnection::Secret::Environment;
        c.environmentVariable = "SWMMVIS_TEST_NOT_SET";
        QVERIFY(run(c, ask()));
        QVERIFY(mReply.detail.contains("SWMMVIS_TEST_NOT_SET"));
        c.secret = AiConnection::Secret::Stored;
        c.id = "has-no-key";
        QVERIFY(run(c, ask()));
        QVERIFY(mReply.detail.contains("No key"));
        c.id = "one";
        c.model.clear();
        QVERIFY(run(c, ask()));
        QVERIFY(mReply.detail.contains("model"));
        c.model = "m";
        c.address = QUrl("https://api.example.com/v1"); // The host policy says no.
        QVERIFY(run(c, ask()));
        QVERIFY(mReply.detail.contains("api.example.com"));
        c.address = QUrl("http://api.example.com/v1");
        QVERIFY(run(c, ask()));
        QVERIFY(mReply.detail.contains("https"));
        QCOMPARE(server.requests.size(), 0);
    }
    void keySources()
    {
        StandInServer server;
        server.answer = data("anthropic_text.sse");
        auto c = connection(server, true);
        qputenv("SWMMVIS_TEST_KEY", "from-environment");
        c.secret = AiConnection::Secret::Environment;
        c.environmentVariable = "SWMMVIS_TEST_KEY";
        QVERIFY(run(c, ask()));
        QCOMPARE(server.requests.last().headers.value("authorization"),
                 QByteArray("Bearer from-environment"));
        qunsetenv("SWMMVIS_TEST_KEY");
        c.secret = AiConnection::Secret::None;
        QVERIFY(run(c, ask()));
        QVERIFY(!server.requests.last().headers.contains("authorization"));
    }
    void stopping()
    {
        StandInServer server;
        server.answer = data("anthropic_tools.sse");
        server.stall = true;
        auto *call = mClient->send(connection(server, true), ask());
        QPointer<AiCall> alive(call);
        QSignalSpy pieces(call, &AiCall::delta), ends(call, &AiCall::finished);
        QVERIFY(pieces.wait(kPatienceMs));
        call->cancel();
        call->cancel();
        QCOMPARE(ends.size(), 0);
        QTRY_COMPARE(ends.size(), 1);
        QVERIFY(ends[0][0].value<AiReply>().cancelled);
        QTRY_VERIFY(!alive);
        QCOMPARE(ends.size(), 1);
    }
    void modelLists()
    {
        StandInServer server;
        QList<AiModel> models;
        QString error;
        bool answered = false;
        const auto list = [&](const AiConnection &c) {
            answered = false;
            mClient->models(c, this, [&](const QList<AiModel> &found, const QString &problem) {
                models = found;
                error = problem;
                answered = true;
            });
            return QTest::qWaitFor([&] { return answered; }, kPatienceMs);
        };
        server.answer = R"({"data":[{"id":"b","display_name":"Model B"},{"id":"a","display_name":"Model A"}],"has_more":false})";
        QVERIFY(list(connection(server, true)));
        QCOMPARE(server.requests.last().line, QByteArray("GET /v1/models?limit=1000 HTTP/1.1"));
        QCOMPARE(models.size(), 2);
        QCOMPARE(models[0].name, QString("Model A"));
        server.answer = R"({"object":"list","data":[{"id":"local-model"}]})";
        QVERIFY(list(connection(server, false)));
        QCOMPARE(server.requests.last().line, QByteArray("GET /v1/models HTTP/1.1"));
        QCOMPARE(models[0].name, QString("local-model"));
        server.status = "401 Unauthorized";
        server.answer = R"({"error":{"message":"Bad key"}})";
        QVERIFY(list(connection(server, false)));
        QVERIFY(models.isEmpty() && error.contains("Bad key"));
    }
};
QTEST_GUILESS_MAIN(AiClientTest)
#include "test_ai_client.moc"
