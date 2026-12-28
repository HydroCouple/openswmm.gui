/**
 * @file extension.cpp
 * @brief Installed-SDK example: ask a connected AI provider, with one tool.
 * @details Lists the user's connections, streams a reply with IAiConnections, runs the one tool
 * the model may call and continues the conversation. The extension never sees a key.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include <sdk/ExtensionHost.hpp>
#include <sdk/IAiConnections.hpp>
#include <sdk/IGuiExtension.hpp>
#include <sdk/ISessionEvents.hpp>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

using namespace OpenSWMM::Sdk;

/** @brief A panel with a connection picker, a question and the conversation. */
class AiExample final : public QObject, public IGuiExtension, public IDockPanelFactory
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OPENSWMM_GUI_EXTENSION_IID FILE "plugin.json")
    Q_INTERFACES(OpenSWMM::Sdk::IGuiExtension)
public:
    ExtensionInfo info() const override
    {
        return {"org.openswmm.ai-example",
                "AI example",
                "Ask a connected AI provider about the open models",
                "1.0.0",
                "OpenSWMM",
                {},
                "GPL-3.0-or-later",
                {}};
    }
    bool initialize(ExtensionHost *host, QString *error) override
    {
        mAi = qobject_cast<IAiConnections *>(host->lifetime());
        mSessions = qobject_cast<ISessionEvents *>(host->lifetime());
        if (!mAi || !mSessions) {
            if (error)
                *error = tr("This example needs SDK 1.15 AI connections.");
            return false;
        }
        host->observe(this, [this](const QString &event, const QVariantMap &) {
            if (event == "aiConnectionsChanged")
                listConnections();
        });
        return host->ui()->registerDockPanelFactory(this);
    }
    void shutdown() override
    {
        mAi = nullptr;
        mSessions = nullptr;
    }
    QStringList contributions() const override { return {"dock"}; }
    QString id() const override { return "ask"; }
    QString title() const override { return tr("AI example"); }
    QWidget *create(ExtensionHost *) override
    {
        const auto name = [this](const char *local) { return "ext." + info().id + "." + local; };
        auto *widget = new QWidget;
        auto *layout = new QVBoxLayout(widget);
        mConnection = new QComboBox(widget);
        mConnection->setObjectName(name("connection"));
        mConversation = new QPlainTextEdit(widget);
        mConversation->setObjectName(name("conversation"));
        mConversation->setReadOnly(true);
        mQuestion = new QLineEdit(widget);
        mQuestion->setObjectName(name("question"));
        mAsk = new QPushButton(tr("Ask"), widget);
        mAsk->setObjectName(name("ask"));
        mStop = new QPushButton(tr("Stop"), widget);
        mStop->setObjectName(name("stop"));
        mStop->setEnabled(false);
        auto *row = new QHBoxLayout;
        row->addWidget(mQuestion, 1);
        row->addWidget(mAsk);
        row->addWidget(mStop);
        layout->addWidget(mConnection);
        layout->addWidget(mConversation, 1);
        layout->addLayout(row);
        connect(mAsk, &QPushButton::clicked, this, &AiExample::ask);
        connect(mQuestion, &QLineEdit::returnPressed, mAsk, &QPushButton::click);
        connect(mStop, &QPushButton::clicked, this, [this] {
            if (mAi)
                mAi->cancelAiRequest(mCall);
        });
        listConnections();
        return widget;
    }

private:
    void listConnections()
    {
        if (!mAi || !mConnection)
            return;
        const auto chosen = mConnection->currentData().toString();
        mConnection->clear();
        for (const auto &connection : mAi->aiConnections()) {
            mConnection->addItem(tr("%1 (%2)").arg(connection.name, connection.model), connection.id);
            if (chosen.isEmpty() ? connection.isDefault : connection.id == chosen)
                mConnection->setCurrentIndex(mConnection->count() - 1);
        }
    }
    void ask()
    {
        AiPart question;
        question.text = mQuestion->text().trimmed();
        if (question.text.isEmpty() || !mCall.isNull())
            return;
        mQuestion->clear();
        mConversation->appendPlainText(tr("You: %1\n").arg(question.text));
        AiMessage message;
        message.parts = {question};
        mTurnStart = mMessages.size();
        mMessages.append(message);
        send();
    }
    /** @brief Send the conversation; the reply continues it. */
    void send()
    {
        AiRequest request;
        request.system = "You answer questions about the storm water models open in SWMMVis.";
        request.messages = mMessages;
        request.tools = {{"open_models", "List the names of the models that are open.",
                          {{"type", "object"}, {"properties", QJsonObject()}}}};
        QString error;
        // The widget is the context: closing it stops the request.
        mCall = mAi->sendAiRequest(
            mConnection->currentData().toString(), request, mConversation,
            [this](const AiDelta &delta) {
                if (delta.kind == AiDelta::Kind::Text)
                    mConversation->insertPlainText(delta.text);
            },
            [this](const AiReply &reply) { finished(reply); }, &error);
        setBusy(!mCall.isNull());
        if (mCall.isNull())
            failed(error);
    }
    void finished(const AiReply &reply)
    {
        mCall = {};
        setBusy(false);
        if (reply.stop != AiReply::Stop::Finished && reply.stop != AiReply::Stop::ToolCalls) {
            failed(reply.detail.isEmpty() ? tr("The reply is not complete.") : reply.detail);
            return;
        }
        mMessages.append(reply.message); // As it is: the provider needs its own content back.
        const auto calls = reply.toolCalls();
        if (calls.isEmpty()) {
            mConversation->appendPlainText({});
            return;
        }
        // One result for every call, all in the next message.
        AiMessage results;
        for (const auto &call : calls) {
            AiPart result;
            result.kind = AiPart::Kind::ToolResult;
            result.callId = call.callId;
            result.toolName = call.toolName;
            result.isError = !call.problem.isEmpty() || call.toolName != "open_models";
            result.text = result.isError ? tr("This call is not valid.") : openModels();
            mConversation->appendPlainText(tr("[%1: %2]\n").arg(call.toolName, result.text));
            results.parts.append(result);
        }
        mMessages.append(results);
        send();
    }
    QString openModels() const
    {
        QStringList names;
        for (const auto &session : mSessions->stateSnapshot().sessions)
            names += session.title;
        return names.isEmpty() ? tr("No model is open.") : names.join(", ");
    }
    /** @brief Show a failure and take the unfinished turn back, so a question can follow. */
    void failed(const QString &reason)
    {
        mMessages.resize(mTurnStart);
        mConversation->appendPlainText(tr("[%1]\n").arg(reason));
    }
    void setBusy(bool busy)
    {
        mAsk->setEnabled(!busy);
        mStop->setEnabled(busy);
        mConnection->setEnabled(!busy);
    }

    IAiConnections *mAi = nullptr;
    ISessionEvents *mSessions = nullptr;
    QList<AiMessage> mMessages; ///< The conversation, only ever added to within a turn.
    qsizetype mTurnStart = 0;   ///< Where the current question begins.
    QUuid mCall;                ///< The running request, or null.
    QPointer<QComboBox> mConnection;
    QPointer<QPlainTextEdit> mConversation;
    QPointer<QLineEdit> mQuestion;
    QPointer<QPushButton> mAsk, mStop;
};
#include "extension.moc"
