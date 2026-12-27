/**
 * @file      test_journal_recorder.cpp
 * @brief     The journal follows the undo stack: pushes, undo, redo, merges, limits and commits.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/journalrecorder.h"

#include <QCoreApplication>
#include <QTest>
#include <QUndoStack>

#include <functional>

using openswmmvis::history::JournalRecorder;

namespace
{

/// A command that reports a model change when it runs, as the model layer's signals do.
class Edit : public QUndoCommand
{
public:
    Edit(const QString &text, std::function<void()> changed, int mergeId = -1)
        : QUndoCommand(text), mChanged(std::move(changed)), mMergeId(mergeId)
    {
    }
    void redo() override
    {
        if (mChanged)
            mChanged();
    }
    void undo() override
    {
        if (mChanged)
            mChanged();
    }
    int id() const override { return mMergeId; }
    bool mergeWith(const QUndoCommand *) override { return mMergeId != -1; }

private:
    std::function<void()> mChanged;
    int mMergeId;
};

} // namespace

class TestJournalRecorder : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();
    void modelCommandsAreJournaled();
    void viewCommandsAreNot();
    void undoAndRedoFlagTheEntry();
    void aMergeAddsNoEntry();
    void aPushAfterUndoDropsTheRedoTail();
    void theUndoLimitDropsNoEntry();
    void undoPastACommitIsAnEdit();
    void aClearAddsNothing();
    void aMacroIsOneEntry();
    void renamesCarryTheirObjects();
    void aChangeOutsideTheStackMarksNoCommand();

private:
    Edit *modelEdit(const QString &text, int mergeId = -1)
    {
        return new Edit(text, [this] { mRecorder->noteModelChange(); }, mergeId);
    }

    QUndoStack *mStack = nullptr;
    JournalRecorder *mRecorder = nullptr;
    QStringList mLog;
};

void TestJournalRecorder::init()
{
    mLog.clear();
    mStack = new QUndoStack(this);
    JournalRecorder::Sinks sinks;
    sinks.append = [this](const QString &text, const QString &refs) {
        mLog << (refs.isEmpty() ? QStringLiteral("append:%1").arg(text)
                                : QStringLiteral("append:%1 %2").arg(text, refs));
    };
    sinks.undo = [this](const QString &text) { mLog << QStringLiteral("undo:%1").arg(text); };
    sinks.redo = [this](const QString &text) { mLog << QStringLiteral("redo:%1").arg(text); };
    mRecorder = new JournalRecorder(mStack, sinks, this);
}

void TestJournalRecorder::cleanup()
{
    delete mRecorder;
    delete mStack;
}

void TestJournalRecorder::modelCommandsAreJournaled()
{
    mStack->push(modelEdit(QStringLiteral("Move J7")));
    mStack->push(modelEdit(QStringLiteral("Delete C3")));
    QCOMPARE(mLog,
             QStringList({QStringLiteral("append:Move J7"), QStringLiteral("append:Delete C3")}));
}

void TestJournalRecorder::viewCommandsAreNot()
{
    mStack->push(new Edit(QStringLiteral("Pan"), {}));
    mStack->push(modelEdit(QStringLiteral("Move J7")));
    mStack->undo();
    mStack->undo(); // the pan
    mStack->redo();
    QCOMPARE(mLog, QStringList({QStringLiteral("append:Move J7"), QStringLiteral("undo:Move J7")}));
}

void TestJournalRecorder::undoAndRedoFlagTheEntry()
{
    mStack->push(modelEdit(QStringLiteral("A")));
    mStack->push(modelEdit(QStringLiteral("B")));
    mStack->setIndex(0); // two undos at once, as the undo view does
    mStack->redo();
    QCOMPARE(mLog, QStringList({QStringLiteral("append:A"), QStringLiteral("append:B"),
                                QStringLiteral("undo:B"), QStringLiteral("undo:A"),
                                QStringLiteral("redo:A")}));
}

void TestJournalRecorder::aMergeAddsNoEntry()
{
    mStack->push(modelEdit(QStringLiteral("Move J7"), 7));
    mStack->push(modelEdit(QStringLiteral("Move J7"), 7));
    QCOMPARE(mStack->count(), 1);
    QCOMPARE(mLog, QStringList({QStringLiteral("append:Move J7")}));
}

void TestJournalRecorder::aPushAfterUndoDropsTheRedoTail()
{
    mStack->push(modelEdit(QStringLiteral("A")));
    mStack->push(modelEdit(QStringLiteral("B")));
    mStack->undo();
    mStack->push(modelEdit(QStringLiteral("C"))); // same count, same index as a redo of B
    QCOMPARE(mStack->count(), 2);
    QCOMPARE(mLog, QStringList({QStringLiteral("append:A"), QStringLiteral("append:B"),
                                QStringLiteral("undo:B"), QStringLiteral("append:C")}));
}

void TestJournalRecorder::theUndoLimitDropsNoEntry()
{
    mStack->setUndoLimit(2); // the stack is still empty, as the limit requires
    for (const char *text : {"A", "B", "C", "D"})
        mStack->push(modelEdit(QString::fromLatin1(text)));
    QCOMPARE(mStack->count(), 2);
    mStack->undo();
    QCOMPARE(mLog, QStringList({QStringLiteral("append:A"), QStringLiteral("append:B"),
                                QStringLiteral("append:C"), QStringLiteral("append:D"),
                                QStringLiteral("undo:D")}));
}

void TestJournalRecorder::undoPastACommitIsAnEdit()
{
    mStack->push(modelEdit(QStringLiteral("A")));
    mRecorder->markCommitted();
    mStack->push(modelEdit(QStringLiteral("B")));
    mStack->undo(); // B is not committed: its entry is flagged
    mStack->undo(); // A is: undoing it is an edit
    mStack->redo();
    QCOMPARE(mLog, QStringList({QStringLiteral("append:A"), QStringLiteral("append:B"),
                                QStringLiteral("undo:B"), QStringLiteral("append:Undo A"),
                                QStringLiteral("append:A")}));
    // A push below the commit point starts uncommitted commands again.
    mStack->push(modelEdit(QStringLiteral("C")));
    mStack->undo();
    QCOMPARE(mLog.last(), QStringLiteral("undo:C"));
}

void TestJournalRecorder::aClearAddsNothing()
{
    mStack->push(modelEdit(QStringLiteral("A")));
    mStack->clear();
    mStack->push(modelEdit(QStringLiteral("B")));
    mStack->undo();
    QCOMPARE(mLog, QStringList({QStringLiteral("append:A"), QStringLiteral("append:B"),
                                QStringLiteral("undo:B")}));
}

void TestJournalRecorder::aMacroIsOneEntry()
{
    mStack->beginMacro(QStringLiteral("Split C4 at J12"));
    mStack->push(modelEdit(QStringLiteral("Add J12")));
    mStack->push(modelEdit(QStringLiteral("Add C4a")));
    mStack->endMacro();
    QCOMPARE(mLog, QStringList({QStringLiteral("append:Split C4 at J12")}));
}

void TestJournalRecorder::renamesCarryTheirObjects()
{
    mStack->push(new Edit(QStringLiteral("Rename J1"), [this] {
        mRecorder->noteRename(QStringLiteral("node"), QStringLiteral("J1"), QStringLiteral("J1a"));
    }));
    QCOMPARE(
        mLog,
        QStringList({QStringLiteral(
            "append:Rename J1 [{\"id\":\"J1a\",\"kind\":\"node\",\"renamed_from\":\"J1\"}]")}));
}

void TestJournalRecorder::aChangeOutsideTheStackMarksNoCommand()
{
    mRecorder->noteModelChange(); // a dialog edits the model without a command
    QCoreApplication::processEvents();
    mStack->push(new Edit(QStringLiteral("Pan"), {}));
    QVERIFY(mLog.isEmpty());
}

QTEST_GUILESS_MAIN(TestJournalRecorder)
#include "test_journal_recorder.moc"
