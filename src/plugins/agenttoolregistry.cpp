/**
 * @file agenttoolregistry.cpp
 * @brief The tools extensions offer to an assistant.
 * @author Caleb Buahin <caleb.buahin@gmail.com>
 * @date 2026
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license GPL-3.0-or-later
 */
#include "plugins/agenttoolregistry.h"
#include <QDebug>
#include <QRegularExpression>
#include <QThread>

using namespace OpenSWMM::Sdk;
namespace openswmmvis
{
namespace
{
/** @brief Run an extension's function; one that throws must not take the application with it.
 * @return What went wrong, or empty. */
template <class Function> QString guarded(const QString &extension, Function function)
{
    QString problem;
    try {
        function();
    } catch (const std::exception &exception) {
        problem = QString::fromUtf8(exception.what());
    } catch (...) {
        problem = QStringLiteral("unknown exception");
    }
    if (!problem.isEmpty())
        qWarning().noquote() << "Extension tool" << extension << "failed:" << problem;
    return problem;
}
} // namespace

AgentToolRegistry *AgentToolRegistry::forWindow(QObject *window)
{
    if (!window || QThread::currentThread() != window->thread())
        return nullptr;
    if (auto *found = window->findChild<AgentToolRegistry *>(Qt::FindDirectChildrenOnly))
        return found;
    return new AgentToolRegistry(window);
}

QString AgentToolRegistry::add(const AgentToolInfo &info, QObject *context, Run run,
                               std::function<void(const QUuid &)> cancel)
{
    static const QRegularExpression allowed(QStringLiteral("^[A-Za-z0-9_]{1,40}$"));
    const auto &tool = info.tool;
    if (!allowed.match(tool.name).hasMatch())
        return QStringLiteral("A tool's name holds 1 to 40 letters, digits and underscores.");
    if (tool.title.trimmed().isEmpty() || tool.description.trimmed().isEmpty())
        return QStringLiteral("A tool needs a title and a description.");
    if (tool.schema[QStringLiteral("type")] != QStringLiteral("object"))
        return QStringLiteral("A tool's schema must describe an object.");
    if (!context || context->thread() != thread() || !run)
        return QStringLiteral("A tool needs a GUI-thread context and a function to run.");
    const Key key{info.extensionId, tool.name};
    if (mTools.contains(key))
        return QStringLiteral("This extension already has a tool with this name.");
    const auto gone = connect(context, &QObject::destroyed, this,
                              [this, key] { remove(key.first, key.second); });
    mTools.insert(key, {info, context, std::move(run), std::move(cancel), gone});
    emit changed();
    return {};
}

void AgentToolRegistry::remove(const QString &extension, const QString &name)
{
    const Key key{extension, name};
    if (!mTools.contains(key))
        return;
    disconnect(mTools.take(key).gone);
    for (const auto &id : mCalls.keys())
        if (mCalls.value(id).tool == key)
            answer(id, {QStringLiteral("The tool was withdrawn before it answered."), true});
    emit changed();
}

void AgentToolRegistry::removeExtension(const QString &extension)
{
    for (const auto &id : mCalls.keys())
        if (const auto call = mCalls.value(id); call.caller == extension) {
            disconnect(call.gone);
            mCalls.remove(id);
            stop(call.tool, id);
        }
    for (const auto &key : mTools.keys())
        if (key.first == extension)
            remove(key.first, key.second);
}

QList<AgentToolInfo> AgentToolRegistry::tools() const
{
    QList<AgentToolInfo> found;
    for (const auto &tool : mTools)
        found.append(tool.info);
    return found;
}

QUuid AgentToolRegistry::call(const QString &caller, const QString &extension, const QString &name,
                              const QJsonObject &arguments, QObject *context, Answer finished,
                              QString *error)
{
    const auto refuse = [error](const QString &reason) {
        if (error)
            *error = reason;
        return QUuid();
    };
    const Key key{extension, name};
    if (!context || context->thread() != thread() || !finished)
        return refuse(QStringLiteral("A tool call needs a GUI-thread context and a receiver."));
    if (!mTools.contains(key))
        return refuse(QStringLiteral("This tool is no longer available."));
    const auto id = QUuid::createUuid();
    const auto gone = connect(context, &QObject::destroyed, this, [this, id] {
        const auto call = mCalls.take(id);
        stop(call.tool, id);
    });
    mCalls.insert(id, {key, caller, context, std::move(finished), gone});
    const QPointer<AgentToolRegistry> self(this);
    const auto run = mTools.value(key).run; // The tool may withdraw itself while it runs.
    const auto problem = guarded(extension, [&] {
        run(id, arguments, [self, id](const AgentToolResult &result) {
            if (self)
                self->answer(id, result);
        });
    });
    if (self && !problem.isEmpty())
        answer(id, {QStringLiteral("The tool failed: %1").arg(problem), true});
    return id;
}

void AgentToolRegistry::answer(const QUuid &id, const AgentToolResult &result)
{
    if (!mCalls.contains(id))
        return; // Answered already, or nobody waits.
    const auto call = mCalls.take(id);
    disconnect(call.gone);
    // Later, so that the caller has the call's identity before its answer.
    if (call.context)
        QMetaObject::invokeMethod(
            call.context,
            [call, result] { guarded(call.caller, [&] { call.finished(result); }); },
            Qt::QueuedConnection);
}

void AgentToolRegistry::stop(const Key &tool, const QUuid &id)
{
    const auto cancel = mTools.value(tool).cancel;
    if (cancel)
        guarded(tool.first, [&] { cancel(id); });
}

void AgentToolRegistry::cancel(const QString &caller, const QUuid &id)
{
    const auto call = mCalls.value(id);
    if (mCalls.contains(id) && call.caller == caller)
        stop(call.tool, id);
}
} // namespace openswmmvis
