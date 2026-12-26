/**
 * @file      test_savedprofilesdialog.cpp
 * @brief     The Saved profiles manager: its list, kind filters with counts, find, Open (button,
 *            double click), Rename/Duplicate/Delete on the selection, the reopen setting, and a
 *            selection that survives the list refreshing.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */
#include "project/profilesectionstore.h"
#include "project/savedprofilesmodel.h"
#include "ui/dialogs/savedprofilesdialog.h"

#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QToolButton>
#include <QtTest>

using ProfileSection::Definition;
using ProfileSection::ProfileKind;
using openswmmvis::project::ModelProfile;
using openswmmvis::project::ModelProfilesAccess;
using openswmmvis::project::SavedProfileEntry;
using openswmmvis::project::SavedProfilesModel;
using openswmmvis::ui::SavedProfilesDialog;

namespace
{
Definition pond()
{
    Definition d;
    d.id = "pond";
    d.title = "Pond section A";
    d.scenePolyline = {{0, 0}, {150, 0}};
    d.sceneCRS = "EPSG:32618";
    d.horizontalUnits = "m";
    d.primarySourceId = "run";
    d.sources.append({"run", "/models/run.h5", {}});
    return d;
}

Definition trunk()
{
    Definition d;
    d.kind = ProfileKind::Network;
    d.id = "trunk";
    d.title = "Trunk main";
    d.networkLinks = {"C1", "C2"};
    d.networkNodes = {"J1", "J2", "O1"};
    return d;
}

struct Model {
    QList<ModelProfile> profiles{{"Interceptor east", {"C4", "C5"}}};
    ModelProfilesAccess access()
    {
        return {[this] { return profiles; },
                [this](const QList<ModelProfile> &next, QString *) {
                    profiles = next;
                    return true;
                }};
    }
};

QString selectedName(QListView *list)
{
    return list->currentIndex().data(SavedProfilesModel::NameRole).toString();
}

void select(QListView *list, const QString &name)
{
    for (int row = 0; row < list->model()->rowCount(); ++row) {
        const QModelIndex index = list->model()->index(row, 0);
        if (index.data(SavedProfilesModel::NameRole).toString() == name) {
            list->setCurrentIndex(index);
            return;
        }
    }
}
} // namespace

class TestSavedProfilesDialog : public QObject
{
    Q_OBJECT
private slots:
    /**
     * @brief The list shows every saved profile; the kind filters carry their counts and the
     * count line follows the filter and the find box.
     */
    void filtersAndFindNarrowTheList()
    {
        ProfileSectionStore store;
        QVERIFY(store.saveDefinition(pond()));
        QVERIFY(store.saveDefinition(trunk()));
        Model model;
        SavedProfilesDialog dialog(&store, model.access(), QStringLiteral("/data/bellinge.oswp"));
        auto *list = dialog.findChild<QListView *>("savedProfilesList");
        auto *count = dialog.findChild<QLabel *>("savedProfilesCount");
        auto *all = dialog.findChild<QToolButton *>("filterAll");
        auto *network = dialog.findChild<QToolButton *>("filterNetwork");
        auto *section = dialog.findChild<QToolButton *>("filterSection");
        auto *find = dialog.findChild<QLineEdit *>("savedProfilesFind");
        QVERIFY(list && count && all && network && section && find);
        QVERIFY(dialog.findChild<QLabel *>("savedProfilesProject")->text().contains("bellinge.oswp"));
        QCOMPARE(list->model()->rowCount(), 3);
        QCOMPARE(all->text(), QStringLiteral("All (3)"));
        QCOMPARE(network->text(), QStringLiteral("1D network (2)"));
        QCOMPARE(section->text(), QStringLiteral("2D section (1)"));
        QCOMPARE(count->text(), QStringLiteral("3 of 3 profiles shown"));
        QVERIFY(all->isChecked());

        section->click();
        QCOMPARE(list->model()->rowCount(), 1);
        QCOMPARE(count->text(), QStringLiteral("1 of 3 profiles shown"));
        all->click();
        find->setText(QStringLiteral("east"));
        QCOMPARE(list->model()->rowCount(), 1);
        QCOMPARE(list->model()->index(0, 0).data(SavedProfilesModel::NameRole).toString(),
                 QStringLiteral("Interceptor east"));
        find->clear();

        QVERIFY(store.removeDefinition("pond"));
        QCOMPARE(section->text(), QStringLiteral("2D section (0)"));
        QCOMPARE(count->text(), QStringLiteral("2 of 2 profiles shown"));
    }

    /**
     * @brief The buttons act on the selected profile: none selected, none enabled; Open and a
     * double click ask to open it; rename, duplicate and delete change the list; the selection
     * survives the list refreshing.
     */
    void actionsUseTheSelection()
    {
        ProfileSectionStore store;
        QVERIFY(store.saveDefinition(pond()));
        QVERIFY(store.saveDefinition(trunk()));
        Model model;
        SavedProfilesDialog dialog(&store, model.access(), {});
        dialog.resize(900, 520);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto *list = dialog.findChild<QListView *>("savedProfilesList");
        auto *open = dialog.findChild<QPushButton *>("savedProfileOpen");
        auto *rename = dialog.findChild<QPushButton *>("savedProfileRename");
        auto *duplicate = dialog.findChild<QPushButton *>("savedProfileDuplicate");
        auto *remove = dialog.findChild<QPushButton *>("savedProfileDelete");
        QVERIFY(list && open && rename && duplicate && remove);
        list->setCurrentIndex({});
        QVERIFY(!open->isEnabled() && !rename->isEnabled() && !duplicate->isEnabled() &&
                !remove->isEnabled());

        QSignalSpy opened(&dialog, &SavedProfilesDialog::openRequested);
        select(list, "Trunk main");
        QVERIFY(open->isEnabled() && rename->isEnabled());
        open->click();
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened[0][0].value<SavedProfileEntry>().definitionId, QStringLiteral("trunk"));
        const QRect cell = list->visualRect(list->currentIndex());
        // A real double click presses first; the view opens what was pressed.
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, cell.center());
        QTest::mouseDClick(list->viewport(), Qt::LeftButton, {}, cell.center());
        QCOMPARE(opened.count(), 2);

        auto renamedPond = pond();
        renamedPond.title = "Pond A";
        QVERIFY(store.saveDefinition(renamedPond)); // the list refreshes
        QCOMPARE(selectedName(list), QStringLiteral("Trunk main"));

        QVERIFY(dialog.renameSelected(QStringLiteral("Trunk")));
        QCOMPARE(store.definitions()[1].title, QStringLiteral("Trunk"));
        QCOMPARE(selectedName(list), QStringLiteral("Trunk"));
        QVERIFY(dialog.duplicateSelected());
        QCOMPARE(store.definitions().size(), 3);
        QCOMPARE(selectedName(list), QStringLiteral("Trunk (copy)"));
        QVERIFY(dialog.removeSelected());
        QCOMPARE(store.definitions().size(), 2);
        QCOMPARE(list->model()->rowCount(), 3);
    }

    /**
     * @brief The reopen setting shows what it is given and reports changes.
     */
    void reopenSettingReportsChanges()
    {
        ProfileSectionStore store;
        Model model;
        SavedProfilesDialog dialog(&store, model.access(), {});
        auto *reopen = dialog.findChild<QCheckBox *>("reopenProfiles");
        QVERIFY(reopen);
        QVERIFY(reopen->isChecked());
        QSignalSpy changed(&dialog, &SavedProfilesDialog::reopenChanged);
        dialog.setReopen(false);
        QVERIFY(!reopen->isChecked());
        QCOMPARE(changed.count(), 0);
        reopen->click();
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed[0][0].toBool(), true);
    }
};

QTEST_MAIN(TestSavedProfilesDialog)
#include "test_savedprofilesdialog.moc"
