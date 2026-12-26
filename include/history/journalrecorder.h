/**
 * @file      journalrecorder.h
 * @brief     Mirrors a window's undo stack into the project's edit journal.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 *
 * Every command that changes the model is journaled with its text when it is pushed; undoing
 * it flags the entry undone and redoing it clears the flag. A command changes the model when
 * the window reports a model change (noteModelChange()) while the command runs: view commands
 * such as pan and zoom are not journaled. The journal is written through callbacks, so the
 * recorder needs no engine.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#ifndef JOURNALRECORDER_H
#define JOURNALRECORDER_H

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QUndoCommand;
class QUndoStack;

namespace openswmmvis::history
{

class JournalRecorder : public QObject
{
    Q_OBJECT

public:
    /// Where entries go; ScenarioService::journalAppend, journalUndo and journalRedo.
    struct Sinks {
        std::function<void(const QString &description, const QString &objectRefsJson)> append;
        std::function<void(const QString &description)> undo;
        std::function<void(const QString &description)> redo;
    };

    JournalRecorder(QUndoStack *stack, Sinks sinks, QObject *parent = nullptr);

    /// The model changed: the command running now is journaled. Call on every model signal.
    void noteModelChange();
    /// An object was renamed while the command ran; @p kind is node, link, subcatchment, ...
    void noteRename(const QString &kind, const QString &oldId, const QString &newId);
    /// A commit stamped the entries: undoing a command below this point is a new edit.
    void markCommitted();

private:
    void onStackChanged();

    QPointer<QUndoStack> mStack;
    Sinks mSinks;
    QVector<const QUndoCommand *> mCommands; ///< The stack's commands at the last change.
    int mIndex = 0;                          ///< The stack's index at the last change.
    int mCommitted = 0;                      ///< Commands below this are in a revision.
    QSet<const QUndoCommand *> mJournaled;   ///< Commands that changed the model.
    bool mModelChanged = false;
    QStringList mRenames; ///< JSON objects of the renames noted since the last change.
};

} // namespace openswmmvis::history

#endif // JOURNALRECORDER_H
