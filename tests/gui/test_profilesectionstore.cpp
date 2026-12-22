/**
 * @file      test_profilesectionstore.cpp
 * @brief     Tests for profilesectionstore.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "project/profilesectionstore.h"
#include <QTimeZone>
#include <QtTest>
class TestProfileSectionStore : public QObject
{
    Q_OBJECT
    /**
     *
     * @brief Build the valid profile definition reused by owner/restore tests.
     * @return Owned section-a definition with two-point scene path in EPSG:32618/meters,
     * source-a and path /models/run.h5. That path is metadata only and need not exist;
     * no file/model is opened or store mutated here.
     *
     */
    ProfileSection::Definition definition()
    {
        ProfileSection::Definition d;
        d.id = "section-a";
        d.title = "Combined levels";
        d.scenePolyline = {{0, 0}, {10, 0}};
        d.sceneCRS = "EPSG:32618";
        d.horizontalUnits = "m";
        d.primarySourceId = "source-a";
        d.sources.append({"source-a", "/models/run.h5", {}});
        return d;
    }
private slots:
    /**
     *
     * @brief Require per-owner definition isolation, silent identical save and exact edit signals
     * for replacement/removal.
     *
     */
    void saveReplaceNoOpAndOwnerIsolation()
    {
        QObject a, b;
        auto *s = ProfileSectionStore::forOwner(&a);
        auto *t = ProfileSectionStore::forOwner(&b);
        QSignalSpy edits(s, &ProfileSectionStore::edited);
        QString error;
        auto d = definition();
        QVERIFY2(s->saveDefinition(d, &error), qPrintable(error));
        QCOMPARE(edits.count(), 1);
        QVERIFY(s->saveDefinition(d, &error));
        QCOMPARE(edits.count(), 1);
        QVERIFY(t->definitions().isEmpty());
        d.title = "Revised";
        QVERIFY(s->saveDefinition(d, &error));
        QCOMPARE(s->definitions().size(), 1);
        QCOMPARE(edits.count(), 2);
        QVERIFY(!s->removeDefinition("unknown"));
        QCOMPARE(edits.count(), 2);
        QVERIFY(s->removeDefinition(d.id));
        QCOMPARE(edits.count(), 3);
    }
    /**
     *
     * @brief Require JSON restore to preserve an unavailable source path without emitting edited
     * or opening that source.
     *
     */
    void restoreDoesNotMarkDirtyAndRetainsUnavailableSource()
    {
        ProfileSectionStore original, restored;
        QString error;
        QVERIFY(original.saveDefinition(definition(), &error));
        QJsonArray data;
        QVERIFY(original.serialize("/models", data, &error));
        QSignalSpy edits(&restored, &ProfileSectionStore::edited);
        QVERIFY2(restored.restore(data, "/models", &error), qPrintable(error));
        QCOMPARE(edits.count(), 0);
        QCOMPARE(restored.definitions()[0].sources[0].path, QString("/models/run.h5"));
    }
    /**
     *
     * @brief Require malformed restore to retain prior sections and block later
     * serialization/save/remove, preserving the caller output sentinel.
     *
     */
    void malformedRestoreCannotEraseOrResavePriorSections()
    {
        ProfileSectionStore s;
        QString error;
        QVERIFY(s.saveDefinition(definition(), &error));
        QVERIFY(!s.restore(QJsonArray{42}, "/models", &error));
        QCOMPARE(s.definitions().size(), 1);
        QJsonArray out{QString("sentinel")};
        QVERIFY(!s.serialize("/models", out, &error));
        QCOMPARE(out, QJsonArray{QString("sentinel")});
        QVERIFY(!s.saveDefinition(definition(), &error));
        QVERIFY(!s.removeDefinition("section-a"));
    }
    /**
     *
     * @brief Require 1000 saved definitions to serialize/restore while a 1001st is refused
     * without edited signal.
     *
     */
    void saveLimitMatchesRestoreLimit()
    {
        ProfileSectionStore store;
        QString error;
        auto d = definition();
        for (int i = 0; i < 1000; ++i) {
            d.id = QString::number(i);
            QVERIFY(store.saveDefinition(d, &error));
        }
        QSignalSpy edits(&store, &ProfileSectionStore::edited);
        d.id = "overflow";
        QVERIFY(!store.saveDefinition(d, &error));
        QCOMPARE(edits.count(), 0);
        QJsonArray data;
        QVERIFY(store.serialize("/models", data, &error));
        ProfileSectionStore restored;
        QVERIFY(restored.restore(data, "/models", &error));
        QCOMPARE(restored.definitions().size(), 1000);
    }
    /**
     *
     * @brief Require restore of duplicate section IDs to fail without publishing either
     * definition.
     *
     */
    void duplicateIdentifiersRefusedAtomically()
    {
        ProfileSectionStore s;
        QString error;
        auto d = definition();
        auto j = ProfileSection::definitionToJson(d, "/models");
        QVERIFY(!s.restore(QJsonArray{j, j}, "/models", &error));
        QVERIFY(s.definitions().isEmpty());
    }
    /**
     * @brief The store stamps an entry's saved time (UTC) when its content changes, and only
     * then: re-saving the same content, whatever time it carries, keeps the stamp and signals
     * nothing; a restored entry keeps the time it was saved with.
     */
    void saveStampsTheTimeWhenContentChanges()
    {
        ProfileSectionStore store;
        QSignalSpy edits(&store, &ProfileSectionStore::edited);
        const QDateTime before = QDateTime::currentDateTimeUtc();
        auto d = definition();
        QVERIFY(store.saveDefinition(d));
        const QDateTime first = store.definitions()[0].savedAt;
        QVERIFY(first.isValid());
        QCOMPARE(first.timeSpec(), Qt::UTC);
        QVERIFY(first >= before.addMSecs(-1) && first <= QDateTime::currentDateTimeUtc());

        d.savedAt = QDateTime(QDate(2001, 1, 1), QTime(0, 0), QTimeZone::UTC);
        QVERIFY(store.saveDefinition(d));
        QCOMPARE(store.definitions()[0].savedAt, first);
        QCOMPARE(edits.count(), 1);

        QTest::qWait(5);
        d.title = "Revised";
        QVERIFY(store.saveDefinition(d));
        QVERIFY(store.definitions()[0].savedAt > first);
        QCOMPARE(edits.count(), 2);

        QJsonArray payload;
        QVERIFY(store.serialize({}, payload));
        ProfileSectionStore restored;
        QVERIFY(restored.restore(payload, {}));
        QCOMPARE(restored.definitions()[0].savedAt, store.definitions()[0].savedAt);
    }
    /**
     * @brief Sections and network profiles share one store and its order; definitions(kind)
     * lists one kind, and a mixed list writes version 1 and 2 entries that restore unchanged.
     */
    void definitionsByKindKeepStoreOrder()
    {
        ProfileSectionStore store;
        ProfileSection::Definition network;
        network.kind = ProfileSection::ProfileKind::Network;
        network.id = "network-1";
        network.title = "Trunk A";
        network.networkLinks = {"C1"};
        network.networkNodes = {"J1", "O1"};
        auto second = definition();
        second.id = "section-b";
        QVERIFY(store.saveDefinition(definition()));
        QVERIFY(store.saveDefinition(network));
        QVERIFY(store.saveDefinition(second));
        QCOMPARE(store.definitions().size(), 3);
        const auto sections = store.definitions(ProfileSection::ProfileKind::Section);
        QCOMPARE(sections.size(), 2);
        QCOMPARE(sections[0].id, QStringLiteral("section-a"));
        QCOMPARE(sections[1].id, QStringLiteral("section-b"));
        const auto networks = store.definitions(ProfileSection::ProfileKind::Network);
        QCOMPARE(networks.size(), 1);
        QCOMPARE(networks[0].id, QStringLiteral("network-1"));

        QJsonArray payload;
        QString error;
        QVERIFY2(store.serialize({}, payload, &error), qPrintable(error));
        QCOMPARE(payload.size(), 3);
        QCOMPARE(payload[0].toObject().value("version").toInt(), 2); // saved time
        QCOMPARE(payload[1].toObject().value("version").toInt(), 2);
        QCOMPARE(payload[1].toObject().value("kind").toString(), QStringLiteral("network"));
        ProfileSectionStore restored;
        QVERIFY2(restored.restore(payload, {}, &error), qPrintable(error));
        QJsonArray again;
        QVERIFY(restored.serialize({}, again, &error));
        QCOMPARE(again, payload);
        QCOMPARE(restored.definitions(ProfileSection::ProfileKind::Network).size(), 1);
    }
};
QTEST_GUILESS_MAIN(TestProfileSectionStore)
#include "test_profilesectionstore.moc"
