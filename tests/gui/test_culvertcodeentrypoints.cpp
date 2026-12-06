/**
 * @file      test_culvertcodeentrypoints.cpp
 * @brief     The culvert code chooser opens from every place a conduit's Culvert Code is edited:
 *            the Properties cell of one conduit, its Attribute Table cell, the Properties cell of
 *            a multi-selection, and the Attribute Table's Apply Value. OK writes the chosen code
 *            the way that place always wrote it (table and multi-selection edits undo in one
 *            step); Cancel writes nothing; the chooser marks the codes that suit the conduit.
 *
 * Workplan: workplans/CULVERT_CODE_EDITOR_2026-12-06.md (slice 3). Fixtures, settings and
 * images of each chooser are written to CULVERT_ENTRY_OUTPUT for review.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/mapundostack.h"
#include "map/tools/maptoolidentify.h"
#include "selection/selectionmanager.h"
#include "ui/dialogs/culvertcodedialog.h"
#include "ui/panels/attributetablepanel.h"
#include "ui/panels/propertiespanel.h"
#include "ui/properties/culvertcodes.h"

#include <openswmm/engine/openswmm_links.h>

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QItemSelectionModel>
#include <QListView>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QTest>
#include <QTimer>
#include <QTreeView>

#include <memory>

using openswmmvis::ui::CulvertCodeDialog;

namespace
{

QString outputDir()
{
    return QStringLiteral(CULVERT_ENTRY_OUTPUT);
}

/*! The two-conduit fixture (C1 and X1, both circular), copied where it can be reviewed. */
std::unique_ptr<SWMMModelLayer> openFixture(const QString &name)
{
    if (!QDir().mkpath(outputDir()))
        return {};
    const QString path = QDir(outputDir()).filePath(name);
    QFile::remove(path);
    if (!QFile::copy(QStringLiteral(CULVERT_ENTRY_FIXTURE), path))
        return {};
    auto layer = std::make_unique<SWMMModelLayer>(path, nullptr);
    QList<QString> warnings, errors;
    if (!layer->loadModel(warnings, errors))
        return {};
    return layer;
}

int culvertCode(SWMM_Engine engine, const char *link)
{
    int code = -1;
    swmm_link_get_culvert_code(engine, swmm_link_index(engine, link), &code);
    return code;
}

bool setUp(SWMM_Engine engine, const char *link, int shape, int code)
{
    const int index = swmm_link_index(engine, link);
    const double rise = shape == SWMM_XSECT_CIRCULAR ? 1.0 : 3.0;
    return index >= 0 &&
           swmm_link_set_xsect(engine, index, shape, rise, 5.0, 0.0, 0.0) == SWMM_OK &&
           swmm_link_set_culvert_code(engine, index, code) == SWMM_OK;
}

QModelIndex tileOf(const QListView *palette, int code)
{
    const QAbstractItemModel *model = palette->model();
    for (int row = 0; row < model->rowCount(); ++row) {
        const QModelIndex index = model->index(row, 0);
        if (!index.data(CulvertCodeDialog::HeadingRole).toBool() &&
            index.data(CulvertCodeDialog::CodeRole).toInt() == code)
            return index;
    }
    return {};
}

/*! What the chooser showed when it opened. */
struct Seen {
    bool opened = false;
    int code = -1;           ///< the code it opened on
    bool circularOk = false; ///< code 1 (circular concrete) drawn as suited
    bool boxOk = false;      ///< code 9 (box) drawn as suited
};

/*! Answers the chooser the next modal loop shows: records what it shows, saves its image as
 *  @p image, picks @p code and presses OK, or Cancel when @p accept is false. Any other modal
 *  window is closed, so a wrong path fails instead of hanging. */
void answerChooser(Seen *seen, int code, bool accept, const QString &image)
{
    QTimer::singleShot(0, [=] {
        QWidget *modal = QApplication::activeModalWidget();
        auto *dialog = qobject_cast<CulvertCodeDialog *>(modal);
        if (!dialog) {
            if (modal)
                modal->close();
            return;
        }
        auto *palette = dialog->findChild<QListView *>(QStringLiteral("culvertCodePalette"));
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        if (!palette || !buttons) {
            dialog->reject();
            return;
        }
        seen->opened = true;
        seen->code = dialog->selectedCode();
        seen->circularOk = tileOf(palette, 1).data(CulvertCodeDialog::SuitedRole).toBool();
        seen->boxOk = tileOf(palette, 9).data(CulvertCodeDialog::SuitedRole).toBool();
        palette->setCurrentIndex(tileOf(palette, code));
        QCoreApplication::processEvents();
        dialog->grab().save(QDir(outputDir()).filePath(image + QStringLiteral(".png")));
        buttons->button(accept ? QDialogButtonBox::Ok : QDialogButtonBox::Cancel)->click();
    });
}

/*! Opens @p cell's editor and returns its "… — Edit…" button, or null. */
QPushButton *cellButton(QAbstractItemView *view, const QModelIndex &cell)
{
    view->scrollTo(cell);
    view->setCurrentIndex(cell);
    if (!view->indexWidget(cell))
        view->edit(cell);
    QWidget *editor = view->indexWidget(cell);
    if (!editor)
        return nullptr;
    QList<QPushButton *> buttons = editor->findChildren<QPushButton *>();
    if (auto *self = qobject_cast<QPushButton *>(editor))
        buttons.prepend(self);
    for (QPushButton *button : buttons)
        if (button->text().endsWith(QStringLiteral("Edit…")))
            return button;
    return nullptr;
}

bool hasCombo(QAbstractItemView *view, const QModelIndex &cell)
{
    QWidget *editor = view->indexWidget(cell);
    return editor && (qobject_cast<QComboBox *>(editor) || editor->findChild<QComboBox *>());
}

QModelIndex propertyCell(const QAbstractItemModel *model, const QString &label,
                         const QModelIndex &parent = {})
{
    for (int r = 0; r < model->rowCount(parent); ++r) {
        const QModelIndex name = model->index(r, 0, parent);
        if (name.data().toString() == label)
            return model->index(r, 1, parent);
        if (const QModelIndex found = propertyCell(model, label, name); found.isValid())
            return found;
    }
    return {};
}

void showIdentified(PropertiesPanel &properties, SWMMModelLayer *layer, const QString &name)
{
    IdentifyResult result;
    result.layerName = layer->name();
    result.features = {layer->identifyByName(
        name, SWMMModelLayer::kindMaskForObjectType(int(SWMMObjectRef::Link)))};
    properties.showIdentifyResults({result});
}

/*! The Attribute Table's view and the cell of @p link in its Culvert Code column. */
QModelIndex tableCell(QTableView *view, const QString &link)
{
    const QAbstractItemModel *model = view->model();
    int column = -1;
    for (int c = 0; c < model->columnCount() && column < 0; ++c)
        if (model->headerData(c, Qt::Horizontal).toString() == QStringLiteral("Culvert Code"))
            column = c;
    for (int r = 0; r < model->rowCount() && column >= 0; ++r)
        if (model->index(r, 0).data().toString() == link)
            return model->index(r, column);
    return {};
}

} // namespace

class TestCulvertCodeEntryPoints : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(QDir().mkpath(outputDir()));
        QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
        QCoreApplication::setApplicationName(QStringLiteral("culvert-code-entry-points-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           outputDir() + QStringLiteral("/settings"));
    }

    void init() { QSettings().clear(); }

    /*! One conduit in Properties: the cell opens a "label — Edit…" button, not a list; the
     *  button opens the chooser on the conduit's code with its barrel's codes marked; OK writes
     *  the choice to the engine, Cancel writes nothing. */
    void propertiesCellOpensTheChooser()
    {
        auto layer = openFixture(QStringLiteral("properties-cell.inp"));
        QVERIFY(layer);
        const auto engine = layer->engine();
        QVERIFY(setUp(engine, "C1", SWMM_XSECT_RECT_CLOSED, 0));
        MapCanvas canvas;
        layer->setEditCanvas(&canvas);
        PropertiesPanel properties;
        properties.setProject(layer.get());
        showIdentified(properties, layer.get(), QStringLiteral("C1"));
        properties.resize(700, 1000);
        properties.show();
        QVERIFY(QTest::qWaitForWindowExposed(&properties));
        auto *tree = properties.findChild<QTreeView *>();
        QVERIFY(tree);
        tree->expandAll();
        const QModelIndex cell = propertyCell(tree->model(), QStringLiteral("Culvert Code"));
        QVERIFY(cell.isValid());

        QPointer<QPushButton> button = cellButton(tree, cell);
        QVERIFY2(!hasCombo(tree, cell), "the Culvert Code cell still opens a list");
        QVERIFY2(button, "the Culvert Code cell opened no Edit… button");
        QVERIFY2(button->text().startsWith(culvertCodeLabel(0)), qPrintable(button->text()));

        Seen seen;
        answerChooser(&seen, 17, true, QStringLiteral("properties-box-choose-17"));
        button->click();
        QVERIFY2(seen.opened, "the button opened no culvert code chooser");
        QCOMPARE(seen.code, 0);
        QVERIFY2(seen.boxOk && !seen.circularOk, "a box conduit marks the box codes only");
        QCOMPARE(culvertCode(engine, "C1"), 17);
        QVERIFY(button);
        QVERIFY2(button->text().startsWith(culvertCodeLabel(17)), qPrintable(button->text()));

        Seen cancelled;
        answerChooser(&cancelled, 5, false, QStringLiteral("properties-box-cancel"));
        button->click();
        QVERIFY(cancelled.opened);
        QCOMPARE(cancelled.code, 17);
        QCOMPARE(culvertCode(engine, "C1"), 17);
    }

    /*! The Attribute Table's Culvert Code cell opens the same button and chooser; OK writes
     *  through the table, so the edit undoes. */
    void attributeTableCellOpensTheChooser()
    {
        auto layer = openFixture(QStringLiteral("table-cell.inp"));
        QVERIFY(layer);
        const auto engine = layer->engine();
        QVERIFY(setUp(engine, "C1", SWMM_XSECT_CIRCULAR, 3));
        MapCanvas canvas;
        SelectionManager selection;
        AttributeTablePanel table;
        table.setProject(layer.get(), &selection, &canvas);
        table.showModelCategory(layer.get(), SWMMModelLayer::CatConduits);
        table.resize(2400, 600);
        table.show();
        QVERIFY(QTest::qWaitForWindowExposed(&table));
        auto *view = table.findChild<QTableView *>();
        QVERIFY(view);
        const QModelIndex cell = tableCell(view, QStringLiteral("C1"));
        QVERIFY(cell.isValid());

        QPointer<QPushButton> button = cellButton(view, cell);
        QVERIFY2(!hasCombo(view, cell), "the Culvert Code cell still opens a list");
        QVERIFY2(button, "the Culvert Code cell opened no Edit… button");
        QVERIFY2(button->text().startsWith(culvertCodeLabel(3)), qPrintable(button->text()));

        const int before = canvas.undoStack()->count();
        Seen seen;
        answerChooser(&seen, 6, true, QStringLiteral("table-circular-choose-6"));
        button->click();
        QVERIFY2(seen.opened, "the button opened no culvert code chooser");
        QCOMPARE(seen.code, 3);
        QVERIFY2(seen.circularOk && !seen.boxOk, "a circular conduit marks the circular codes");
        QTRY_COMPARE(culvertCode(engine, "C1"), 6);
        QCOMPARE(canvas.undoStack()->count(), before + 1);
        QTRY_COMPARE(tableCell(view, QStringLiteral("C1")).data().toString(), culvertCodeLabel(6));
        canvas.undoStack()->undo();
        QCOMPARE(culvertCode(engine, "C1"), 3);
    }

    /*! Two conduits in Properties: the shared cell opens the chooser; with two barrels nothing
     *  is marked, with one barrel its codes are; OK writes both conduits in one undo step. */
    void multiSelectionWritesEveryConduit()
    {
        auto layer = openFixture(QStringLiteral("multi-selection.inp"));
        QVERIFY(layer);
        const auto engine = layer->engine();
        QVERIFY(setUp(engine, "C1", SWMM_XSECT_RECT_CLOSED, 17));
        QVERIFY(setUp(engine, "X1", SWMM_XSECT_CIRCULAR, 0));
        MapCanvas canvas;
        PropertiesPanel properties;
        properties.setProject(layer.get());
        const QList<SWMMObjectRef> refs{{SWMMObjectRef::Link, QStringLiteral("C1")},
                                        {SWMMObjectRef::Link, QStringLiteral("X1")}};
        properties.showSelection(&canvas, refs);
        properties.resize(700, 1000);
        properties.show();
        QVERIFY(QTest::qWaitForWindowExposed(&properties));
        auto *tree = properties.findChild<QTreeView *>();
        QVERIFY(tree);
        tree->expandAll();
        QModelIndex cell = propertyCell(tree->model(), QStringLiteral("Culvert Code"));
        QVERIFY(cell.isValid());
        QCOMPARE(cell.data().toString(), QStringLiteral("Mixed"));

        QPointer<QPushButton> button = cellButton(tree, cell);
        QVERIFY2(!hasCombo(tree, cell), "the Culvert Code cell still opens a list");
        QVERIFY2(button, "the Culvert Code cell opened no Edit… button");
        Seen mixed;
        answerChooser(&mixed, 30, true, QStringLiteral("multi-two-barrels-choose-30"));
        button->click();
        QVERIFY2(mixed.opened, "the button opened no culvert code chooser");
        QCOMPARE(mixed.code, -1); // Mixed: nothing chosen until the user picks a tile
        QVERIFY2(mixed.circularOk && mixed.boxOk, "two barrels: nothing is dimmed");
        QTRY_COMPARE(culvertCode(engine, "C1"), 30);
        QCOMPARE(culvertCode(engine, "X1"), 30);
        QCOMPARE(canvas.undoStack()->count(), 1);
        canvas.undoStack()->undo();
        QCOMPARE(culvertCode(engine, "C1"), 17);
        QCOMPARE(culvertCode(engine, "X1"), 0);

        // One barrel shared by both: its codes are marked.
        QVERIFY(setUp(engine, "X1", SWMM_XSECT_RECT_CLOSED, 17));
        properties.showSelection(&canvas, refs);
        tree->expandAll();
        cell = propertyCell(tree->model(), QStringLiteral("Culvert Code"));
        QVERIFY(cell.isValid());
        button = cellButton(tree, cell);
        QVERIFY(button);
        Seen shared;
        answerChooser(&shared, 20, true, QStringLiteral("multi-box-choose-20"));
        button->click();
        QVERIFY(shared.opened);
        QCOMPARE(shared.code, 17);
        QVERIFY2(shared.boxOk && !shared.circularOk, "two box conduits mark the box codes");
        QTRY_COMPARE(culvertCode(engine, "C1"), 20);
        QCOMPARE(culvertCode(engine, "X1"), 20);
    }

    /*! The Attribute Table's "Apply Culvert Code value to N selected rows…" asks with the
     *  chooser, not a list of 58 labels, and writes every selected conduit in one undo step. */
    void applyValueOpensTheChooser()
    {
        auto layer = openFixture(QStringLiteral("apply-value.inp"));
        QVERIFY(layer);
        const auto engine = layer->engine();
        QVERIFY(setUp(engine, "C1", SWMM_XSECT_CIRCULAR, 1));
        QVERIFY(setUp(engine, "X1", SWMM_XSECT_CIRCULAR, 2));
        MapCanvas canvas;
        SelectionManager selection;
        AttributeTablePanel table;
        table.setProject(layer.get(), &selection, &canvas);
        table.showModelCategory(layer.get(), SWMMModelLayer::CatConduits);
        table.resize(1200, 600);
        table.show();
        QVERIFY(QTest::qWaitForWindowExposed(&table));
        auto *view = table.findChild<QTableView *>();
        QVERIFY(view);
        const QModelIndex cell = tableCell(view, QStringLiteral("C1"));
        QVERIFY(cell.isValid());
        view->selectAll();
        view->scrollTo(cell);
        QCoreApplication::processEvents();

        Seen seen;
        bool chosen = false;
        QTimer::singleShot(0, &table, [&] {
            auto *menu = table.findChild<QMenu *>(QString(), Qt::FindDirectChildrenOnly);
            if (!menu)
                return;
            for (QAction *action : menu->actions())
                if (action->text().startsWith(QStringLiteral("Apply \"Culvert Code\""))) {
                    answerChooser(&seen, 44, true, QStringLiteral("apply-value-choose-44"));
                    chosen = true;
                    action->trigger();
                    break;
                }
            menu->close();
        });
        QVERIFY(QMetaObject::invokeMethod(&table, "onContextMenuRequested",
                                          Q_ARG(QPoint, view->visualRect(cell).center())));
        QVERIFY2(chosen, "no Apply value… entry for the Culvert Code column");
        QVERIFY2(seen.opened, "Apply value… opened no culvert code chooser");
        QCOMPARE(seen.code, 1);
        QVERIFY2(seen.circularOk && !seen.boxOk, "two circular conduits mark the circular codes");
        QTRY_COMPARE(culvertCode(engine, "C1"), 44);
        QCOMPARE(culvertCode(engine, "X1"), 44);
        canvas.undoStack()->undo();
        QCOMPARE(culvertCode(engine, "C1"), 1);
        QCOMPARE(culvertCode(engine, "X1"), 2);
    }
};

QTEST_MAIN(TestCulvertCodeEntryPoints)
#include "test_culvertcodeentrypoints.moc"
