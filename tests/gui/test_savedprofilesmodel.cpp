/**
 * @file      test_savedprofilesmodel.cpp
 * @brief     The Saved profiles manager's model: one row per saved profile (project and model),
 *            its detail and saved-time lines, the kind and text filters, and rename, duplicate and
 *            delete acting where each profile is saved.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "project/profilesectionstore.h"
#include "project/savedprofilesmodel.h"

#include <QtTest>

using ProfileSection::Definition;
using ProfileSection::ProfileKind;
using openswmmvis::project::ModelProfile;
using openswmmvis::project::ModelProfilesAccess;
using openswmmvis::project::SavedProfileEntry;
using openswmmvis::project::SavedProfilesFilter;
using openswmmvis::project::SavedProfilesModel;
using Origin = SavedProfileEntry::Origin;

namespace
{
/** @brief A 150 m section (two legs) with one scalar and its marker at 121.0 m. */
Definition pond()
{
    Definition d;
    d.id = "pond";
    d.title = "Pond section A";
    d.scenePolyline = {{0, 0}, {90, 0}, {90, -60}};
    d.sceneCRS = "EPSG:32618";
    d.horizontalUnits = "m";
    d.primarySourceId = "run";
    d.sources.append({"run", "/models/run.h5", {}});
    ProfileSection::SeriesDefinition scalar;
    scalar.id = "v";
    scalar.sourceId = "run";
    scalar.variableKey = "velocity";
    scalar.role = ProfileSection::SeriesRole::Scalar;
    d.series.append(scalar);
    d.view = ProfileSection::ViewState{};
    d.view->markerStation = 121.0;
    return d;
}

Definition trunk()
{
    Definition d;
    d.kind = ProfileKind::Network;
    d.id = "trunk";
    d.title = "Trunk main";
    d.networkLinks = {"C1", "C2", "C3"};
    d.networkNodes = {"J1", "J2", "J3", "O1"};
    d.view = ProfileSection::ViewState{};
    d.view->markerShown = false;
    return d;
}

/** @brief The model's [PROFILES], in memory. */
struct Model {
    QList<ModelProfile> profiles{{"Trunk main", {"C1", "C2", "C3"}},
                                 {"Interceptor east", {"C4", "C5", "C6", "C7", "C8", "C9", "C10",
                                                       "C11", "C12"}}};
    bool refuse = false;
    ModelProfilesAccess access()
    {
        return {[this] { return profiles; },
                [this](const QList<ModelProfile> &next, QString *error) {
                    if (refuse) {
                        if (error)
                            *error = "refused";
                        return false;
                    }
                    profiles = next;
                    return true;
                }};
    }
    QStringList names() const
    {
        QStringList result;
        for (const auto &p : profiles)
            result << p.name;
        return result;
    }
};

QString text(const SavedProfilesModel &model, int row, int role)
{
    return model.data(model.index(row), role).toString();
}

int rowOf(const SavedProfilesModel &model, const QString &name)
{
    for (int row = 0; row < model.rowCount(); ++row)
        if (text(model, row, SavedProfilesModel::NameRole) == name)
            return row;
    return -1;
}
} // namespace

class TestSavedProfilesModel : public QObject
{
    Q_OBJECT
private slots:
    /**
     * @brief Rows list the project's profiles then the model-only ones, each with its kind tag,
     * a detail line and when it was saved.
     */
    void rowsCarryKindDetailAndSavedTime()
    {
        ProfileSectionStore store;
        QVERIFY(store.saveDefinition(pond()));
        QVERIFY(store.saveDefinition(trunk()));
        Model model;
        SavedProfilesModel rows(&store, model.access());
        QCOMPARE(rows.rowCount(), 3);
        QCOMPARE(text(rows, 0, SavedProfilesModel::NameRole), QStringLiteral("Pond section A"));
        QCOMPARE(text(rows, 0, SavedProfilesModel::KindLabelRole), QStringLiteral("2D section"));
        QCOMPARE(text(rows, 0, SavedProfilesModel::DetailRole),
                 QStringLiteral("150 m, 1 scalar, marker at 121.0 m"));
        const QString today =
            QStringLiteral("Saved today at %1")
                .arg(store.definitions()[0].savedAt.toLocalTime().time().toString("HH:mm"));
        QCOMPARE(text(rows, 0, SavedProfilesModel::SavedRole), today);
        QCOMPARE(text(rows, 0, SavedProfilesModel::DefinitionIdRole), QStringLiteral("pond"));

        QCOMPARE(text(rows, 1, SavedProfilesModel::KindLabelRole), QStringLiteral("1D network"));
        QCOMPARE(rows.data(rows.index(1), SavedProfilesModel::OriginRole).toInt(),
                 int(Origin::ProjectAndModel));
        QCOMPARE(text(rows, 1, SavedProfilesModel::DetailRole),
                 QStringLiteral("3 pipes, marker off"));

        QCOMPARE(text(rows, 2, SavedProfilesModel::NameRole), QStringLiteral("Interceptor east"));
        QCOMPARE(rows.data(rows.index(2), SavedProfilesModel::OriginRole).toInt(),
                 int(Origin::Model));
        QCOMPARE(text(rows, 2, SavedProfilesModel::DetailRole),
                 QStringLiteral("9 pipes. Opens with the default look until it is saved here"));
        QCOMPARE(text(rows, 2, SavedProfilesModel::SavedRole),
                 QStringLiteral("Listed in the model"));
        QVERIFY(text(rows, 2, SavedProfilesModel::DefinitionIdRole).isEmpty());
        QCOMPARE(rows.data(rows.index(2), Qt::DisplayRole).toString(),
                 QStringLiteral("Interceptor east"));

        QCOMPARE(rows.count(std::nullopt), 3);
        QCOMPARE(rows.count(ProfileKind::Network), 2);
        QCOMPARE(rows.count(ProfileKind::Section), 1);
        QCOMPARE(rows.entry(1).links, trunk().networkLinks);

        QSignalSpy reset(&rows, &QAbstractItemModel::modelReset);
        QVERIFY(store.removeDefinition("pond"));
        QCOMPARE(reset.count(), 1);
        QCOMPARE(rows.rowCount(), 2);
    }

    /**
     * @brief The filters: kind (all, network, section) and a case-insensitive find on the name.
     */
    void filtersByKindAndName()
    {
        ProfileSectionStore store;
        QVERIFY(store.saveDefinition(pond()));
        QVERIFY(store.saveDefinition(trunk()));
        Model model;
        SavedProfilesModel rows(&store, model.access());
        SavedProfilesFilter filter;
        filter.setSourceModel(&rows);
        QCOMPARE(filter.rowCount(), 3);
        filter.setKind(ProfileKind::Network);
        QCOMPARE(filter.rowCount(), 2);
        filter.setText(QStringLiteral("TRUNK"));
        QCOMPARE(filter.rowCount(), 1);
        filter.setKind(std::nullopt);
        filter.setText(QStringLiteral("section"));
        QCOMPARE(filter.rowCount(), 1);
        QCOMPARE(filter.index(0, 0).data(SavedProfilesModel::NameRole).toString(),
                 QStringLiteral("Pond section A"));
        filter.setText({});
        QCOMPARE(filter.rowCount(), 3);
    }

    /**
     * @brief Rename acts where the profile is saved: the project, the model, or both; a blank
     * name or one already listed is refused, as is a model write the model refuses.
     */
    void renameWhereSaved()
    {
        ProfileSectionStore store;
        QVERIFY(store.saveDefinition(pond()));
        QVERIFY(store.saveDefinition(trunk()));
        Model model;
        SavedProfilesModel rows(&store, model.access());
        QString error;
        QVERIFY(!rows.rename(0, QStringLiteral("  "), &error));
        QVERIFY(!rows.rename(0, QStringLiteral("Trunk main"), &error));
        QVERIFY(!error.isEmpty());

        QVERIFY2(rows.rename(rowOf(rows, "Pond section A"), QStringLiteral("Pond A"), &error),
                 qPrintable(error));
        QCOMPARE(store.definitions()[0].title, QStringLiteral("Pond A"));

        QVERIFY2(rows.rename(rowOf(rows, "Trunk main"), QStringLiteral("Trunk"), &error),
                 qPrintable(error));
        QCOMPARE(store.definitions()[1].title, QStringLiteral("Trunk"));
        QCOMPARE(model.names(), (QStringList{"Trunk", "Interceptor east"}));
        QCOMPARE(rows.rowCount(), 3);

        QVERIFY(rows.rename(rowOf(rows, "Interceptor east"), QStringLiteral("East"), &error));
        QCOMPARE(model.names(), (QStringList{"Trunk", "East"}));

        model.refuse = true;
        QVERIFY(!rows.rename(rowOf(rows, "Trunk"), QStringLiteral("Trunk 2"), &error));
        QCOMPARE(store.definitions()[1].title, QStringLiteral("Trunk"));
    }

    /**
     * @brief Duplicate adds a copy under "(copy)", then "(copy 2)": a section in the project, a
     * network profile in the project and the model, a model-only profile in the model.
     */
    void duplicateAddsACopy()
    {
        ProfileSectionStore store;
        QVERIFY(store.saveDefinition(pond()));
        QVERIFY(store.saveDefinition(trunk()));
        Model model;
        SavedProfilesModel rows(&store, model.access());
        QString error;
        QVERIFY2(rows.duplicate(rowOf(rows, "Pond section A"), &error), qPrintable(error));
        QCOMPARE(store.definitions().size(), 3);
        QCOMPARE(store.definitions()[2].title, QStringLiteral("Pond section A (copy)"));
        QVERIFY(store.definitions()[2].id != QStringLiteral("pond"));
        QCOMPARE(store.definitions()[2].scenePolyline, pond().scenePolyline);
        QVERIFY(rows.duplicate(rowOf(rows, "Pond section A"), &error));
        QCOMPARE(store.definitions()[3].title, QStringLiteral("Pond section A (copy 2)"));

        QVERIFY(rows.duplicate(rowOf(rows, "Trunk main"), &error));
        QCOMPARE(store.definitions()[4].title, QStringLiteral("Trunk main (copy)"));
        QVERIFY(model.names().contains(QStringLiteral("Trunk main (copy)")));

        QVERIFY(rows.duplicate(rowOf(rows, "Interceptor east"), &error));
        QVERIFY(model.names().contains(QStringLiteral("Interceptor east (copy)")));
        QCOMPARE(store.definitions().size(), 5);
    }

    /**
     * @brief Delete removes the profile everywhere it is saved.
     */
    void removeEverywhere()
    {
        ProfileSectionStore store;
        QVERIFY(store.saveDefinition(pond()));
        QVERIFY(store.saveDefinition(trunk()));
        Model model;
        SavedProfilesModel rows(&store, model.access());
        QString error;
        QVERIFY2(rows.remove(rowOf(rows, "Trunk main"), &error), qPrintable(error));
        QCOMPARE(store.definitions().size(), 1);
        QCOMPARE(model.names(), QStringList{"Interceptor east"});
        QVERIFY(rows.remove(rowOf(rows, "Interceptor east"), &error));
        QVERIFY(model.profiles.isEmpty());
        QVERIFY(rows.remove(rowOf(rows, "Pond section A"), &error));
        QVERIFY(store.definitions().isEmpty());
        QCOMPARE(rows.rowCount(), 0);
        QVERIFY(!rows.remove(0, &error));
    }
};

QTEST_GUILESS_MAIN(TestSavedProfilesModel)
#include "test_savedprofilesmodel.moc"
