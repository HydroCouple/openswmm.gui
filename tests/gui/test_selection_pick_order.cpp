/*! \file test_selection_pick_order.cpp
 *  \brief Objects picked one after another keep that order on the model layer.
 *
 *  Plot Profile starts at the first of two selected nodes. The Object Browser
 *  pushes the whole selection to the SelectionManager on each pick (first {J1},
 *  then {J1, O1}). The bus holds a set, and the project window's bridge rebuilt
 *  the layer's ordered selection from it, so a profile's direction followed the
 *  set's hash order, which changes with every launch. Both pick orders are
 *  checked, so the test fails without the fix whatever the hash seed.
 */
#include "layers/swmmmodellayer.h"
#include "project/openswmmvisworkspace.h"
#include "selection/selectionmanager.h"
#include "swmmvisprojectwindow.h"

#include <QDir>
#include <QTest>

namespace
{

QString fixturePath()
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QStringLiteral("typed_selection_fixture.inp"));
}

SWMMObjectRef node(const QString &name)
{
    return {SWMMObjectRef::Node, name};
}

/*! The layer's selection, in its order (what Plot Profile reads its endpoints from). */
QStringList layerOrder(const SWMMModelLayer *layer)
{
    QStringList names;
    for (const auto &element : layer->selectedElements())
        names << element.name;
    return names;
}

} // namespace

class TestSelectionPickOrder : public QObject
{
    Q_OBJECT
    OpenSWMMVisWorkspace *ws = nullptr;
    SWMMVisProjectWindow *window = nullptr;

    /*! Pick nodes one after another as the Object Browser does: each pick
     *  replaces the bus selection with every row picked so far. */
    void pickInOrder(const QStringList &names)
    {
        SelectionManager *bus = window->selectionManager();
        bus->clear();
        QSet<SWMMObjectRef> picked;
        for (const QString &name : names) {
            picked.insert(node(name));
            bus->select(picked, SelectionManager::Replace);
        }
    }

private slots:
    void initTestCase()
    {
        ws = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        window = new SWMMVisProjectWindow(ws, fixturePath(), nullptr);
        QList<QString> warnings, errors;
        QVERIFY(window->loadModel(warnings, errors));
        QVERIFY(window->modelLayer());
    }

    void cleanupTestCase()
    {
        delete window;
        delete ws;
    }

    /** @brief Two nodes picked in either order reach the layer in that order. */
    void twoPicksKeepTheirOrder()
    {
        pickInOrder({QStringLiteral("J1"), QStringLiteral("O1")});
        QCOMPARE(layerOrder(window->modelLayer()),
                 QStringList({QStringLiteral("J1"), QStringLiteral("O1")}));
        pickInOrder({QStringLiteral("O1"), QStringLiteral("J1")});
        QCOMPARE(layerOrder(window->modelLayer()),
                 QStringList({QStringLiteral("O1"), QStringLiteral("J1")}));
    }

    /** @brief Unpicking one node leaves the others in the order they were picked. */
    void unpickingKeepsTheRestInOrder()
    {
        pickInOrder({QStringLiteral("O1"), QStringLiteral("X1"), QStringLiteral("J1")});
        QCOMPARE(layerOrder(window->modelLayer()),
                 QStringList({QStringLiteral("O1"), QStringLiteral("X1"), QStringLiteral("J1")}));
        window->selectionManager()->select(QSet<SWMMObjectRef>{node(QStringLiteral("J1")),
                                                               node(QStringLiteral("O1"))},
                                           SelectionManager::Replace);
        QCOMPARE(layerOrder(window->modelLayer()),
                 QStringList({QStringLiteral("O1"), QStringLiteral("J1")}));
    }
};

QTEST_MAIN(TestSelectionPickOrder)
#include "test_selection_pick_order.moc"
