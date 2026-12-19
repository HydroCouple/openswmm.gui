// Custom editors open in the Properties grid fit their row, and the cross-section editor opens
// at a usable size that it keeps between openings.
// Workplan: workplans/CELL_EDITORS_AND_XSECT_EDITOR_2026-12-06.md

#include "layers/swmmmodellayer.h"
#include "map/mapcanvas.h"
#include "map/tools/maptoolidentify.h"
#include "selection/selectionmanager.h"
#include "ui/dialogs/dialoglayoutpersistence.h"
#include "ui/dialogs/dialoglayoutwatcher.h"
#include "ui/dialogs/linkcompoundeditdialog.h"
#include "ui/editors/dataobjectdraftsession.h"
#include "ui/panels/attributetablepanel.h"
#include "ui/panels/propertiespanel.h"
#include "ui/properties/linkcompoundeditref.h"
#include "ui/theme/chromestyle.h"
#include "ui/theme/thememanager.h"

#include <openswmm/engine/openswmm_links.h>

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSplitter>
#include <QTableView>
#include <QStyleFactory>
#include <QStyleOptionButton>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>

#include <functional>
#include <memory>

using openswmmvis::ui::ThemeManager;

namespace
{
QString dataDir()
{
    return qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."));
}

QString outputDir()
{
    return qEnvironmentVariable(
        "SWMMVIS_CELL_EDITOR_OUTPUT",
        QDir(dataDir()).filePath(QStringLiteral("property_cell_editors_fit")));
}

std::unique_ptr<SWMMModelLayer> openFixture()
{
    auto layer = std::make_unique<SWMMModelLayer>(
        QDir(dataDir()).filePath(QStringLiteral("typed_selection_fixture.inp")), nullptr);
    QList<QString> warnings, errors;
    if (!layer->loadModel(warnings, errors))
        return {};
    return layer;
}

void showIdentified(PropertiesPanel &properties, SWMMModelLayer *layer, int objectType,
                    const QString &name)
{
    IdentifyResult result;
    result.layerName = layer->name();
    result.features = {
        layer->identifyByName(name, SWMMModelLayer::kindMaskForObjectType(objectType))};
    properties.showIdentifyResults({result});
}

/*! Every value cell under \p parent, depth first, with the label of its row. */
void valueCells(const QAbstractItemModel *model, const QModelIndex &parent,
                QList<QPair<QString, QModelIndex>> &out)
{
    for (int r = 0; r < model->rowCount(parent); ++r) {
        const QModelIndex name = model->index(r, 0, parent);
        out.append({name.data().toString(), model->index(r, 1, parent)});
        valueCells(model, name, out);
    }
}

/*! Where \p editor's visible parts do not fit \p cell: a part outside the row, or a button whose
 *  contents are shorter than its text. Empty when everything fits. */
QStringList misfits(QAbstractItemView *tree, const QModelIndex &cell, QWidget *editor,
                    const QString &row)
{
    QStringList out;
    const QRect cellRect = tree->visualRect(cell);
    QList<QWidget *> parts = editor->findChildren<QWidget *>();
    parts.prepend(editor);
    for (QWidget *w : std::as_const(parts)) {
        if (w != editor && !w->isVisibleTo(editor))
            continue;
        const bool button = qobject_cast<QAbstractButton *>(w);
        if (w != editor && !button && !qobject_cast<QComboBox *>(w))
            continue;
        const QRect r(w->mapTo(tree->viewport(), QPoint(0, 0)), w->size());
        const QString what =
            QStringLiteral("%1 [%2 %3]")
                .arg(row, QString::fromLatin1(w->metaObject()->className()), w->objectName());
        if (r.top() < cellRect.top() || r.bottom() > cellRect.bottom())
            out << QStringLiteral("%1: %2 px tall at y %3 in a %4 px row at y %5")
                       .arg(what)
                       .arg(r.height())
                       .arg(r.top())
                       .arg(cellRect.height())
                       .arg(cellRect.top());
        if (auto *push = qobject_cast<QPushButton *>(w); push && !push->text().isEmpty()) {
            QStyleOptionButton opt;
            opt.initFrom(push);
            opt.text = push->text();
            if (push->hasFocus())
                opt.state |= QStyle::State_HasFocus;
            const QRect contents =
                push->style()->subElementRect(QStyle::SE_PushButtonContents, &opt, push);
            const int textHeight = push->fontMetrics().height();
            if (contents.height() < textHeight)
                out << QStringLiteral("%1: text needs %2 px, the button leaves %3")
                           .arg(what)
                           .arg(textHeight)
                           .arg(contents.height());
        }
    }
    return out;
}

/*! Opens the editor of every editable cell in \p cells and, for the custom ones (built from
 *  buttons and pickers; plain text and number editors are line edits sized by the view), returns
 *  where they do not fit. Saves the row with the editor open to \p tag-<label>.png. */
QStringList openEditorsAndMeasure(QAbstractItemView *view,
                                  const QList<QPair<QString, QModelIndex>> &cells,
                                  const QString &tag, int *opened)
{
    QStringList problems;
    for (const auto &[label, cell] : cells) {
        if (!(cell.flags() & Qt::ItemIsEditable))
            continue;
        view->scrollTo(cell);
        view->setCurrentIndex(cell);
        if (!view->indexWidget(cell))
            view->edit(cell);
        QWidget *editor = view->indexWidget(cell);
        if (!editor)
            continue;
        const bool custom = editor->findChild<QAbstractButton *>() ||
                            qobject_cast<QAbstractButton *>(editor) ||
                            editor->findChild<QComboBox *>() || qobject_cast<QComboBox *>(editor);
        if (custom) {
            ++*opened;
            editor->setFocus();
            QCoreApplication::processEvents();
            problems << misfits(view, cell, editor, label);
            QRect band = view->visualRect(cell).adjusted(-4, -6, 4, 6);
            if (auto *tree = qobject_cast<QTreeView *>(view))
                band = band.united(tree->visualRect(cell.siblingAtColumn(0)).adjusted(0, -6, 0, 6));
            view->viewport()->grab(band).save(
                QDir(outputDir())
                    .filePath(QStringLiteral("%1-%2.png")
                                  .arg(tag, QString(label).replace(
                                                QRegularExpression(QStringLiteral("[^A-Za-z0-9]+")),
                                                QStringLiteral("_")))));
        }
        QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : editor,
                        Qt::Key_Escape);
        QCoreApplication::processEvents();
    }
    return problems;
}

void applyTheme(bool highContrast)
{
    qApp->setStyle(
        new openswmmvis::ui::ChromeStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    auto *theme = ThemeManager::instance();
    theme->setMode(ThemeManager::Mode::Light);
    theme->setContrastPreference(highContrast ? ThemeManager::Preference::On
                                              : ThemeManager::Preference::Off);
    theme->apply();
}
} // namespace

class TestPropertyCellEditorsFit : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_settingsDir;

private slots:
    void initTestCase()
    {
        QVERIFY(m_settingsDir.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
        QCoreApplication::setApplicationName(QStringLiteral("cell-editors-fit-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
        QVERIFY(QDir().mkpath(outputDir()));
    }

    void init() { QSettings().clear(); }

    void customEditorsFitTheirRows_data()
    {
        QTest::addColumn<int>("objectType");
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("highContrast");
        for (const bool hc : {false, true}) {
            const QString scheme = hc ? QStringLiteral("hc-light") : QStringLiteral("light");
            const auto add = [&](const char *tag, int type, const char *name) {
                QTest::newRow(qPrintable(QStringLiteral("%1-%2").arg(QLatin1String(tag), scheme)))
                    << type << QString::fromLatin1(name) << hc;
            };
            add("conduit", int(SWMMObjectRef::Link), "C1");
            add("junction", int(SWMMObjectRef::Node), "J1");
            add("outfall", int(SWMMObjectRef::Node), "O1");
            add("subcatchment", int(SWMMObjectRef::Subcatchment), "S1");
            add("raingage", int(SWMMObjectRef::RainGage), "S1");
        }
    }

    /*! Every value cell that opens a custom editor (one the cell does not draw as plain text: a
     *  button, a picker, a combo) lies inside its row, focused, and leaves its text room. */
    void customEditorsFitTheirRows()
    {
        QFETCH(int, objectType);
        QFETCH(QString, name);
        QFETCH(bool, highContrast);
        applyTheme(highContrast);
        auto layer = openFixture();
        QVERIFY(layer);

        PropertiesPanel properties;
        properties.setProject(layer.get());
        if (objectType == int(SWMMObjectRef::RainGage))
            properties.showDataObject(layer.get(), objectType, name);
        else
            showIdentified(properties, layer.get(), objectType, name);
        properties.resize(700, 1400);
        properties.show();
        QVERIFY(QTest::qWaitForWindowExposed(&properties));
        properties.activateWindow();
        QApplication::setActiveWindow(&properties);
        auto *tree = properties.findChild<QTreeView *>();
        QVERIFY(tree);
        tree->expandAll();
        tree->setColumnWidth(0, 260);

        QList<QPair<QString, QModelIndex>> cells;
        valueCells(tree->model(), {}, cells);
        int opened = 0;
        const QStringList problems = openEditorsAndMeasure(
            tree, cells, QString::fromLatin1(QTest::currentDataTag()), &opened);
        QVERIFY2(opened > 0, "no custom editor was opened");
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }

    void attributeTableEditorsFitTheirRows_data()
    {
        QTest::addColumn<int>("category");
        QTest::addColumn<bool>("highContrast");
        for (const bool hc : {false, true}) {
            const QString scheme = hc ? QStringLiteral("hc-light") : QStringLiteral("light");
            const auto add = [&](const char *tag, int category) {
                QTest::newRow(
                    qPrintable(QStringLiteral("table-%1-%2").arg(QLatin1String(tag), scheme)))
                    << category << hc;
            };
            add("conduits", SWMMModelLayer::CatConduits);
            add("junctions", SWMMModelLayer::CatJunctions);
            add("outfalls", SWMMModelLayer::CatOutfalls);
            add("subcatchments", SWMMModelLayer::CatSubcatchments);
            add("raingages", SWMMModelLayer::CatRainGages);
        }
    }

    /*! The Attribute Table opens the same "summary — Edit…" buttons and pickers in its 24 px
     *  rows: each fits its row too. */
    void attributeTableEditorsFitTheirRows()
    {
        QFETCH(int, category);
        QFETCH(bool, highContrast);
        applyTheme(highContrast);
        auto layer = openFixture();
        QVERIFY(layer);
        MapCanvas canvas;
        SelectionManager selection;
        AttributeTablePanel table;
        table.setProject(layer.get(), &selection, &canvas);
        table.showModelCategory(layer.get(), category);
        table.resize(2400, 600);
        table.show();
        QVERIFY(QTest::qWaitForWindowExposed(&table));
        table.activateWindow();
        QApplication::setActiveWindow(&table);
        auto *view = table.findChild<QTableView *>();
        QVERIFY(view);
        QVERIFY(view->model()->rowCount() > 0);

        QList<QPair<QString, QModelIndex>> cells;
        for (int c = 0; c < view->model()->columnCount(); ++c)
            if (!view->isColumnHidden(c))
                cells.append({view->model()->headerData(c, Qt::Horizontal).toString(),
                              view->model()->index(0, c)});
        int opened = 0;
        const QStringList problems = openEditorsAndMeasure(
            view, cells, QString::fromLatin1(QTest::currentDataTag()), &opened);
        QVERIFY2(opened > 0, "no custom editor was opened");
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }

    /*! With nothing saved, the cross-section editor opens large enough that its page needs no
     *  scroll bars and the shape palette shows at least three columns of tiles with every name
     *  whole; it still fits a 13-inch laptop's screen. */
    void xsectionEditorOpensAtAUsableSize()
    {
        applyTheme(false);
        auto layer = openFixture();
        QVERIFY(layer);
        LinkCompoundEditRef ref;
        ref.engine = layer->engine();
        ref.layer = layer.get();
        ref.linkName = QStringLiteral("C1");
        ref.kind = LinkCompoundEditRef::XSection;

        openswmmvis::ui::DialogLayoutWatcher watcher;
        qApp->installEventFilter(&watcher);
        LinkCompoundEditDialog dialog(ref);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QCoreApplication::processEvents();
        dialog.grab().save(
            QDir(outputDir()).filePath(QStringLiteral("xsection-editor-default.png")));

        auto *list = dialog.findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
        QVERIFY(list);
        QScrollArea *page = nullptr;
        for (QWidget *p = list->parentWidget(); p && !page; p = p->parentWidget())
            page = qobject_cast<QScrollArea *>(p);
        QVERIFY(page);
        const QString size = QStringLiteral("%1x%2").arg(dialog.width()).arg(dialog.height());
        QVERIFY2(!page->verticalScrollBar()->isVisible() &&
                     !page->horizontalScrollBar()->isVisible(),
                 qPrintable(QStringLiteral("the page scrolls at %1").arg(size)));
        // Tiles in the first row of the palette, and every label whole: the view elides a
        // label wider than its tile less the text margins on both sides.
        int columns = 0;
        const int firstRow = list->visualRect(list->model()->index(0, 0)).top();
        const int margin =
            list->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, list) + 1;
        QStringList elided;
        for (int i = 0; i < list->count(); ++i) {
            const QModelIndex index = list->model()->index(i, 0);
            const QRect tile = list->visualRect(index);
            if (tile.top() == firstRow)
                ++columns;
            const int text = list->fontMetrics().horizontalAdvance(list->item(i)->text());
            if (tile.width() - 2 * margin < text)
                elided << QStringLiteral("%1 (%2 px in a %3 px tile)")
                              .arg(list->item(i)->text())
                              .arg(text)
                              .arg(tile.width());
        }
        QVERIFY2(columns >= 3,
                 qPrintable(QStringLiteral("%1 tile columns at %2").arg(columns).arg(size)));
        QVERIFY2(elided.isEmpty(),
                 qPrintable(QStringLiteral("elided: ") + elided.join(QStringLiteral(", "))));
        // A 13-inch laptop's usable area (the offscreen test screen is only 800x600).
        const QSize laptop(1280, 800);
        QVERIFY2(laptop.expandedTo(dialog.size()) == laptop,
                 qPrintable(QStringLiteral("%1 does not fit 1280x800").arg(size)));
        dialog.hide();
        qApp->removeEventFilter(&watcher);
    }

    /*! A size the user gives the cross-section editor is the size it opens at next time. */
    void xsectionEditorKeepsItsSize()
    {
        applyTheme(false);
        auto layer = openFixture();
        QVERIFY(layer);
        LinkCompoundEditRef ref;
        ref.engine = layer->engine();
        ref.layer = layer.get();
        ref.linkName = QStringLiteral("C1");
        ref.kind = LinkCompoundEditRef::XSection;

        openswmmvis::ui::DialogLayoutWatcher watcher;
        qApp->installEventFilter(&watcher);
        // Restoring keeps a window on its screen; the offscreen screen is 800x600, so the chosen
        // size fits it (and differs from the size the editor opens at).
        const QSize chosen(760, 520);
        {
            LinkCompoundEditDialog dialog(ref);
            dialog.show();
            QVERIFY(QTest::qWaitForWindowExposed(&dialog));
            dialog.resize(chosen);
            QCoreApplication::processEvents();
            dialog.reject(); // closing saves the layout
        }
        {
            LinkCompoundEditDialog dialog(ref);
            dialog.show();
            QVERIFY(QTest::qWaitForWindowExposed(&dialog));
            QCOMPARE(dialog.size(), chosen);
            dialog.hide();
        }
        qApp->removeEventFilter(&watcher);
    }

    void xsectionEditorFromACell_data()
    {
        QTest::addColumn<int>("shape");
        QTest::addColumn<QString>("label");
        QTest::newRow("trapezoidal")
            << int(SWMM_XSECT_TRAPEZOIDAL) << QStringLiteral("TRAPEZOIDAL");
        QTest::newRow("force-main") << int(SWMM_XSECT_FORCE_MAIN) << QStringLiteral("FORCE_MAIN");
    }

    /*! The cross-section editor as the manual's figure opens it: from the Attribute Table's
     *  "Edit…" button, so the dialog is the cell button's child. Its Close button is the size
     *  of a dialog button anywhere else (an in-view rule squashed it to the row height), and the
     *  conduit's shape tile is in view when the editor opens, after it is resized (the capture
     *  sets 1100x760 after showing it) and when it reopens at a saved size. */
    void xsectionEditorFromACell()
    {
        QFETCH(int, shape);
        QFETCH(QString, label);
        applyTheme(false);
        auto layer = openFixture();
        QVERIFY(layer);
        const int link = swmm_link_index(layer->engine(), "C1");
        QVERIFY(link >= 0);
        QCOMPARE(swmm_link_set_xsect(layer->engine(), link, shape, 3.0, 5.0, 5.0, 5.0), SWMM_OK);

        openswmmvis::ui::DialogLayoutWatcher watcher;
        qApp->installEventFilter(&watcher);
        QDialog reference;
        auto *referenceBox = new QDialogButtonBox(QDialogButtonBox::Close, &reference);
        reference.show();
        QVERIFY(QTest::qWaitForWindowExposed(&reference));
        const int closeHeight = referenceBox->button(QDialogButtonBox::Close)->height();
        reference.hide();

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
        int column = -1;
        for (int c = 0; c < view->model()->columnCount() && column < 0; ++c)
            if (view->model()->headerData(c, Qt::Horizontal).toString() ==
                QStringLiteral("Cross Section"))
                column = c;
        QVERIFY(column >= 0);
        int row = -1;
        for (int r = 0; r < view->model()->rowCount() && row < 0; ++r)
            if (view->model()->index(r, 0).data().toString() == QStringLiteral("C1"))
                row = r;
        QVERIFY(row >= 0);
        const QModelIndex cell = view->model()->index(row, column);

        // Each opening checks the dialog, then closes it (closing saves its layout).
        const auto openFromCell = [&](const std::function<void(LinkCompoundEditDialog *)> &check) {
            view->scrollTo(cell);
            view->setCurrentIndex(cell);
            if (!view->indexWidget(cell))
                view->edit(cell);
            QWidget *editor = view->indexWidget(cell);
            QVERIFY(editor);
            auto *button = qobject_cast<QPushButton *>(editor);
            if (!button)
                button = editor->findChild<QPushButton *>();
            QVERIFY(button);
            bool checked = false;
            QTimer::singleShot(0, [&] {
                auto *dialog =
                    qobject_cast<LinkCompoundEditDialog *>(QApplication::activeModalWidget());
                if (dialog) {
                    QTest::qWaitForWindowExposed(dialog);
                    QCoreApplication::processEvents();
                    check(dialog);
                    checked = true;
                    dialog->reject();
                } else if (QApplication::activeModalWidget()) {
                    QApplication::activeModalWidget()->close();
                }
            });
            button->click();
            QVERIFY2(checked, "the Edit… button opened no cross-section editor");
            QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : editor,
                            Qt::Key_Escape);
            QCoreApplication::processEvents();
        };
        // The shape tile lies wholly inside the palette's viewport.
        const auto tileInView = [&](LinkCompoundEditDialog *dialog, const QString &when) {
            auto *list = dialog->findChild<QListWidget *>(QStringLiteral("xsectionShapeList"));
            if (!list)
                return QStringLiteral("%1: no shape palette").arg(when);
            QListWidgetItem *current = list->currentItem();
            if (!current || current->text() != label)
                return QStringLiteral("%1: the palette's current tile is %2, not %3")
                    .arg(when, current ? current->text() : QStringLiteral("none"), label);
            const QRect tile = list->visualItemRect(current);
            if (!list->viewport()->rect().contains(tile))
                return QStringLiteral("%1: %2's tile at y %3..%4 is outside the %5 px palette"
                                      " (scrolled %6 of %7)")
                    .arg(when, label)
                    .arg(tile.top())
                    .arg(tile.bottom())
                    .arg(list->viewport()->height())
                    .arg(list->verticalScrollBar()->value())
                    .arg(list->verticalScrollBar()->maximum());
            return QString();
        };

        QStringList problems;
        openFromCell([&](LinkCompoundEditDialog *dialog) {
            // A conduit's section is a draft: its Close is the Apply / Revert / Close footer's.
            auto *footer = dialog->findChild<openswmmvis::ui::DataObjectDraftFooter *>();
            QPushButton *close = footer ? footer->closeButton() : nullptr;
            if (!close)
                problems << QStringLiteral("no Close button");
            else if (close->height() != closeHeight)
                problems << QStringLiteral("Close is %1 px, %2 px in a dialog with no parent")
                                .arg(close->height())
                                .arg(closeHeight);
            problems << tileInView(dialog, QStringLiteral("opened"));
            dialog->grab().save(
                QDir(outputDir())
                    .filePath(QStringLiteral("xsection-from-cell-%1-opened.png").arg(label)));
            dialog->resize(1100, 760);
            QTest::qWait(250);
            problems << tileInView(dialog, QStringLiteral("resized to 1100x760"));
            dialog->grab().save(
                QDir(outputDir())
                    .filePath(QStringLiteral("xsection-from-cell-%1-1100x760.png").arg(label)));
            dialog->resize(760, 520);
            QTest::qWait(250);
        });
        openFromCell([&](LinkCompoundEditDialog *dialog) {
            problems << tileInView(
                dialog,
                QStringLiteral("reopened at %1x%2").arg(dialog->width()).arg(dialog->height()));
            dialog->grab().save(
                QDir(outputDir())
                    .filePath(QStringLiteral("xsection-from-cell-%1-reopened.png").arg(label)));
        });
        problems.removeAll(QString());
        qApp->removeEventFilter(&watcher);
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }
};

QTEST_MAIN(TestPropertyCellEditorsFit)
#include "test_property_cell_editors_fit.moc"
