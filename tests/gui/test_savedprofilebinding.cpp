/**
 * @file      test_savedprofilebinding.cpp
 * @brief     An open profile tied to its saved entry: Save, Save as new, live updates, Revert,
 *            and renames or deletions made elsewhere (the Saved profiles manager).
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "project/profilesectionstore.h"
#include "project/savedprofilebinding.h"

#include <QtTest>

using ProfileSection::Definition;
using ProfileSection::ProfileKind;
using openswmmvis::project::SavedProfileBinding;

namespace
{
/** @brief What an open profile shows: a two-link network profile with one display value. */
Definition shown(bool hgl)
{
    Definition d;
    d.kind = ProfileKind::Network;
    d.id = QStringLiteral("draft");
    d.title = QStringLiteral("J1 to O1");
    d.networkLinks = {"C1", "C2"};
    d.networkNodes = {"J1", "J2", "O1"};
    d.displayOptions = QJsonObject{{"version", 1}, {"values", QJsonObject{{"showHGL", hgl}}}};
    d.trackOptions = QJsonObject{{"version", 1}, {"values", QJsonObject{}}};
    return d;
}

bool hglOf(const Definition &d)
{
    return d.displayOptions.value("values").toObject().value("showHGL").toBool();
}

/** @brief A profile tab stand-in: the binding reads and applies its definition. */
struct Tab {
    Definition state = shown(true);
    int applied = 0;
    SavedProfileBinding *bind(ProfileSectionStore *store, QObject *parent)
    {
        return new SavedProfileBinding(
            store, [this] { return state; },
            [this](const Definition &d, QString *) {
                state = d;
                ++applied;
                return true;
            },
            parent);
    }
};
} // namespace

class TestSavedProfileBinding : public QObject
{
    Q_OBJECT
private slots:
    /**
     * @brief An unsaved profile stays out of the store until it is saved under a name; Save
     * without a name is refused. Saving adds one entry under a new ID with that name.
     */
    void unsavedUntilSavedUnderAName()
    {
        QObject owner;
        auto *store = ProfileSectionStore::forOwner(&owner);
        Tab tab;
        auto *binding = tab.bind(store, &owner);
        QSignalSpy changed(binding, &SavedProfileBinding::bindingChanged);
        QVERIFY(!binding->isSaved());
        QString error;
        QVERIFY(!binding->save(&error));
        QVERIFY(!error.isEmpty());
        binding->captureChanged();
        QVERIFY(store->definitions().isEmpty());
        QVERIFY(!binding->saveAs(QStringLiteral("   "), &error));
        QVERIFY(store->definitions().isEmpty());

        QVERIFY2(binding->saveAs(QStringLiteral(" Main line "), &error), qPrintable(error));
        QCOMPARE(changed.count(), 1);
        QVERIFY(binding->isSaved());
        QCOMPARE(binding->savedName(), QStringLiteral("Main line"));
        QCOMPARE(store->definitions().size(), 1);
        const auto saved = store->definitions()[0];
        QCOMPARE(saved.id, binding->savedId());
        QVERIFY(saved.id != QStringLiteral("draft"));
        QCOMPARE(saved.title, QStringLiteral("Main line"));
        QCOMPARE(saved.networkLinks, tab.state.networkLinks);
        QVERIFY(saved.savedAt.isValid());
    }

    /**
     * @brief A saved profile updates its entry as it is edited, keeping its own name over the
     * title the tab reports; edits while the binding applies an entry are not written back.
     */
    void savedProfileFollowsEdits()
    {
        QObject owner;
        auto *store = ProfileSectionStore::forOwner(&owner);
        Tab tab;
        auto *binding = tab.bind(store, &owner);
        QVERIFY(binding->saveAs(QStringLiteral("Main line")));
        QSignalSpy edits(store, &ProfileSectionStore::edited);
        tab.state = shown(false);
        binding->captureChanged();
        QCOMPARE(edits.count(), 1);
        QCOMPARE(hglOf(store->definitions()[0]), false);
        QCOMPARE(store->definitions()[0].title, QStringLiteral("Main line"));
        QCOMPARE(store->definitions()[0].id, binding->savedId());
        binding->captureChanged(); // nothing changed: nothing written
        QCOMPARE(edits.count(), 1);
    }

    /**
     * @brief Revert returns the tab and its entry to the last Save (or to the entry as opened);
     * Save moves that point.
     */
    void revertReturnsToTheLastSave()
    {
        QObject owner;
        auto *store = ProfileSectionStore::forOwner(&owner);
        Tab tab;
        auto *binding = tab.bind(store, &owner);
        QVERIFY(!binding->canRevert());
        QVERIFY(binding->saveAs(QStringLiteral("Main line")));
        QVERIFY(binding->canRevert());
        tab.state = shown(false);
        binding->captureChanged();
        QString error;
        QVERIFY2(binding->revert(&error), qPrintable(error));
        QCOMPARE(hglOf(tab.state), true);
        QCOMPARE(hglOf(store->definitions()[0]), true);

        tab.state = shown(false);
        binding->captureChanged();
        QVERIFY(binding->save(&error));
        tab.state = shown(true);
        binding->captureChanged();
        QVERIFY(binding->revert(&error));
        QCOMPARE(hglOf(tab.state), false);
        QCOMPARE(hglOf(store->definitions()[0]), false);
        QCOMPARE(store->definitions().size(), 1);
    }

    /**
     * @brief Opening a saved entry applies it to the tab and binds to it without writing (the
     * project is not marked changed); an unknown ID is refused and leaves the tab alone.
     */
    void openAppliesAndBindsWithoutWriting()
    {
        QObject owner;
        auto *store = ProfileSectionStore::forOwner(&owner);
        auto saved = shown(false);
        saved.id = QStringLiteral("trunk");
        saved.title = QStringLiteral("Trunk");
        QVERIFY(store->saveDefinition(saved));
        QSignalSpy edits(store, &ProfileSectionStore::edited);
        Tab tab;
        auto *binding = tab.bind(store, &owner);
        QString error;
        QVERIFY(!binding->open(QStringLiteral("missing"), &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(tab.applied, 0);
        QVERIFY(!binding->isSaved());

        QVERIFY2(binding->open(QStringLiteral("trunk"), &error), qPrintable(error));
        QCOMPARE(tab.applied, 1);
        QCOMPARE(hglOf(tab.state), false);
        QCOMPARE(binding->savedId(), QStringLiteral("trunk"));
        QCOMPARE(binding->savedName(), QStringLiteral("Trunk"));
        QCOMPARE(edits.count(), 0);
        tab.state = shown(true);
        binding->captureChanged();
        QVERIFY(binding->revert(&error));
        QCOMPARE(hglOf(tab.state), false);
    }

    /**
     * @brief Save as new copies the profile under a new ID and name and moves the tab to the
     * copy; the original entry no longer follows the tab.
     */
    void saveAsNewMovesToTheCopy()
    {
        QObject owner;
        auto *store = ProfileSectionStore::forOwner(&owner);
        Tab tab;
        auto *binding = tab.bind(store, &owner);
        QVERIFY(binding->saveAs(QStringLiteral("Main line")));
        const QString original = binding->savedId();
        QVERIFY(binding->saveAs(QStringLiteral("Main line, proposed")));
        QVERIFY(binding->savedId() != original);
        QCOMPARE(store->definitions().size(), 2);
        tab.state = shown(false);
        binding->captureChanged();
        for (const auto &d : store->definitions())
            QCOMPARE(hglOf(d), d.id == original);
    }

    /**
     * @brief A rename made elsewhere becomes the tab's name (and stays through later edits); a
     * deletion made elsewhere leaves the tab open but unsaved, and later edits add nothing.
     * rename() renames the entry.
     */
    void renameAndDeleteElsewhere()
    {
        QObject owner;
        auto *store = ProfileSectionStore::forOwner(&owner);
        Tab tab;
        auto *binding = tab.bind(store, &owner);
        QVERIFY(binding->saveAs(QStringLiteral("Main line")));
        QSignalSpy renamed(binding, &SavedProfileBinding::renamed);
        QSignalSpy changed(binding, &SavedProfileBinding::bindingChanged);
        auto entry = store->definitions()[0];
        entry.title = QStringLiteral("Trunk main");
        QVERIFY(store->saveDefinition(entry));
        QCOMPARE(renamed.count(), 1);
        QCOMPARE(renamed[0][0].toString(), QStringLiteral("Trunk main"));
        QCOMPARE(binding->savedName(), QStringLiteral("Trunk main"));
        tab.state = shown(false);
        binding->captureChanged();
        QCOMPARE(store->definitions()[0].title, QStringLiteral("Trunk main"));

        QVERIFY(binding->rename(QStringLiteral("Trunk")));
        QCOMPARE(store->definitions()[0].title, QStringLiteral("Trunk"));
        QCOMPARE(renamed.count(), 1); // its own rename is not news

        const int before = changed.count();
        QVERIFY(store->removeDefinition(binding->savedId()));
        QVERIFY(!binding->isSaved());
        QCOMPARE(changed.count(), before + 1);
        QVERIFY(!binding->canRevert());
        tab.state = shown(true);
        binding->captureChanged();
        QVERIFY(store->definitions().isEmpty());
    }

    /**
     * @brief Without a store (no project) nothing can be saved or opened.
     */
    void noStoreSavesNothing()
    {
        Tab tab;
        QObject owner;
        auto *binding = tab.bind(nullptr, &owner);
        QString error;
        QVERIFY(!binding->hasStore());
        QVERIFY(!binding->saveAs(QStringLiteral("Main line"), &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!binding->open(QStringLiteral("x"), &error));
    }
};

QTEST_GUILESS_MAIN(TestSavedProfileBinding)
#include "test_savedprofilebinding.moc"
