/**
 * @file      test_savedprofiles.cpp
 * @brief     One list of saved profiles: the project's sections and network profiles, then the
 *            model's [PROFILES] entries not already saved in the project.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "project/savedprofiles.h"

#include <QtTest>

using ProfileSection::Definition;
using ProfileSection::ProfileKind;
using openswmmvis::project::ModelProfile;
using openswmmvis::project::SavedProfileEntry;
using Origin = SavedProfileEntry::Origin;

namespace
{
Definition section(const QString &id, const QString &title)
{
    Definition d;
    d.id = id;
    d.title = title;
    return d;
}

Definition network(const QString &id, const QString &title, const QStringList &links)
{
    Definition d;
    d.kind = ProfileKind::Network;
    d.id = id;
    d.title = title;
    d.networkLinks = links;
    return d;
}
} // namespace

class TestSavedProfiles : public QObject
{
    Q_OBJECT
private slots:
    /**
     * @brief Project entries come first in store order; a model profile named like a saved
     * network profile is that entry (tagged project and model); a 2D section never merges with
     * a model profile; the rest of [PROFILES] follows in model order.
     */
    void projectEntriesFirstThenModelOnly()
    {
        const QVector<Definition> definitions{section("s1", "River XS"),
                                              network("n1", "Trunk A", {"C1", "C2"}),
                                              section("s2", "Trunk B")};
        const QList<ModelProfile> model{
            {"Trunk B", {"C9"}}, {"Trunk A", {"C1", "C2"}}, {"Spur", {"C5"}}};
        const auto entries = openswmmvis::project::savedProfileEntries(definitions, model);
        QCOMPARE(entries.size(), 5);

        QCOMPARE(entries[0].name, QStringLiteral("River XS"));
        QCOMPARE(entries[0].kind, ProfileKind::Section);
        QCOMPARE(entries[0].origin, Origin::Project);
        QCOMPARE(entries[0].definitionId, QStringLiteral("s1"));

        QCOMPARE(entries[1].name, QStringLiteral("Trunk A"));
        QCOMPARE(entries[1].kind, ProfileKind::Network);
        QCOMPARE(entries[1].origin, Origin::ProjectAndModel);
        QCOMPARE(entries[1].definitionId, QStringLiteral("n1"));
        QCOMPARE(entries[1].links, (QStringList{"C1", "C2"}));

        QCOMPARE(entries[2].name, QStringLiteral("Trunk B"));
        QCOMPARE(entries[2].kind, ProfileKind::Section);
        QCOMPARE(entries[2].origin, Origin::Project);

        QCOMPARE(entries[3].name, QStringLiteral("Trunk B"));
        QCOMPARE(entries[3].kind, ProfileKind::Network);
        QCOMPARE(entries[3].origin, Origin::Model);
        QVERIFY(entries[3].definitionId.isEmpty());
        QCOMPARE(entries[3].links, QStringList{"C9"});

        QCOMPARE(entries[4].name, QStringLiteral("Spur"));
        QCOMPARE(entries[4].origin, Origin::Model);
    }

    /** @brief Nothing saved lists nothing; a model-only list is all model entries. */
    void emptyAndModelOnlyLists()
    {
        QVERIFY(openswmmvis::project::savedProfileEntries({}, {}).isEmpty());
        const auto entries =
            openswmmvis::project::savedProfileEntries({}, {{"Spur", {"C5"}}, {"Main", {"C1"}}});
        QCOMPARE(entries.size(), 2);
        QCOMPARE(entries[0].name, QStringLiteral("Spur"));
        QCOMPARE(entries[1].name, QStringLiteral("Main"));
        QCOMPARE(entries[1].origin, Origin::Model);
    }

    /** @brief An untitled project entry is listed by its ID, as the saved-section list does. */
    void untitledEntryIsListedByItsId()
    {
        const auto entries =
            openswmmvis::project::savedProfileEntries({section("s1", QString())}, {});
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries[0].name, QStringLiteral("s1"));
    }
};

QTEST_GUILESS_MAIN(TestSavedProfiles)
#include "test_savedprofiles.moc"
