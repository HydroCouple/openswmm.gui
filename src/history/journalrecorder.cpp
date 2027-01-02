/**
 * @file      journalrecorder.cpp
 * @brief     Mirrors a window's undo stack into the project's edit journal.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/journalrecorder.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QUndoStack>

#include <algorithm>
#include <utility>

namespace openswmmvis::history
{

JournalRecorder::JournalRecorder(QUndoStack *stack, Sinks sinks, QObject *parent)
    : QObject(parent), mStack(stack), mSinks(std::move(sinks))
{
    if (!mStack)
        return;
    for (int i = 0; i < mStack->count(); ++i)
        mCommands << mStack->command(i);
    mIndex = mStack->index();
    // Commands already on the stack were made before the journal was kept.
    mCommitted = mIndex;
    connect(mStack, &QUndoStack::indexChanged, this, &JournalRecorder::onStackChanged);
}

void JournalRecorder::noteModelChange()
{
    if (mModelChanged)
        return;
    mModelChanged = true;
    // A command reports its change before the stack moves, in the same call. A change made
    // outside the stack must not mark the next command, so the note lasts one event.
    QTimer::singleShot(0, this, [this] {
        mModelChanged = false;
        mRenames.clear();
    });
}

void JournalRecorder::noteRename(const QString &kind, const QString &oldId, const QString &newId)
{
    const QJsonObject ref{{QStringLiteral("kind"), kind},
                          {QStringLiteral("id"), newId},
                          {QStringLiteral("renamed_from"), oldId}};
    mRenames << QString::fromUtf8(QJsonDocument(ref).toJson(QJsonDocument::Compact));
    noteModelChange();
}

void JournalRecorder::markCommitted()
{
    mCommitted = mIndex;
}

void JournalRecorder::onStackChanged()
{
    if (!mStack)
        return;
    QVector<const QUndoCommand *> now;
    now.reserve(mStack->count());
    for (int i = 0; i < mStack->count(); ++i)
        now << mStack->command(i);
    const int index = mStack->index();
    const bool modelChanged = std::exchange(mModelChanged, false);
    const QStringList renames = std::exchange(mRenames, {});

    // The undo limit drops the oldest commands; a clear drops them all.
    int dropped = int(mCommands.size());
    if (!now.isEmpty() && mCommands.contains(now.first()))
        dropped = int(mCommands.indexOf(now.first()));
    const QVector<const QUndoCommand *> before = mCommands.mid(dropped);
    const int beforeIndex = std::max(0, mIndex - dropped);
    mCommitted = std::max(0, mCommitted - dropped);

    // The applied commands both lists share.
    int same = 0;
    while (same < beforeIndex && same < index && same < before.size() && same < now.size() &&
           before[same] == now[same])
        ++same;

    // Undone, newest first. A command a commit holds is undone by an edit of its own.
    for (int i = beforeIndex - 1; i >= same; --i) {
        if (i >= now.size() || now[i] != before[i] || !mJournaled.contains(before[i]))
            continue; // deleted (a clear), or not a model change
        const QString text = now[i]->text();
        if (i < mCommitted) {
            if (mSinks.append)
                mSinks.append(tr("Undo %1").arg(text), {});
        } else if (mSinks.undo) {
            mSinks.undo(text);
        }
    }

    // Redone or pushed, oldest first.
    for (int i = same; i < index; ++i) {
        const QUndoCommand *command = now[i];
        if (i < before.size() && before[i] == command) {
            if (!mJournaled.contains(command))
                continue;
            if (i < mCommitted) {
                if (mSinks.append)
                    mSinks.append(command->text(), {});
            } else if (mSinks.redo) {
                mSinks.redo(command->text());
            }
            continue;
        }
        // A new command: the commands from here up were never committed.
        mCommitted = std::min(mCommitted, i);
        if (!modelChanged)
            continue;
        mJournaled.insert(command);
        if (mSinks.append)
            mSinks.append(command->text(), renames.isEmpty()
                                               ? QString()
                                               : QLatin1Char('[') + renames.join(QLatin1Char(',')) +
                                                     QLatin1Char(']'));
    }

    // Forget the commands the stack deleted.
    const QSet<const QUndoCommand *> alive(now.cbegin(), now.cend());
    mJournaled.intersect(alive);
    mCommands = now;
    mIndex = index;
}

} // namespace openswmmvis::history
