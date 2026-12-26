/**
 * @file      test_units_surface_sweep.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     I5 surface sweep (workplan FLOW_UNITS_AND_OFFSET_MODE_CONVERSION_AUDIT_PLAN_2026-12-16
 *         section 4): step one project through all six flow units and both offset modes and
 *         scrape every string the main window's surfaces show (Properties for each object type,
 *         the Attribute Table for each category, the Time Series Editor, the 1D profile kept
 *         open through every change). A unit token from the other unit system, or a flow unit
 *         other than the current one, fails the test.
 *
 *         Fixture: tests/gui/data/units_change/cms_surface_sweep.inp, copied next to the output.
 *         Every scraped string is written to tests/gui/data/out/units_audit/sweep/<step>.tsv for
 *         review; the offenders to tests/gui/data/out/units_audit/sweep/offenders.tsv. Strings
 *         that are in fixed units by definition are listed in
 *         tests/gui/data/units_audit/surface_sweep_allowlist.tsv.
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "core/unitsystem.h"
#include "layers/swmmmodellayer.h"
#include "plot/profileplotwidget.h"
#include "plot/profilerouter.h"
#include "selection/selectionmanager.h"
#include "swmmvis.h"
#include "swmmvisprojectwindow.h"
#include "timeseries/timeseriesregistry.h"
#include "ui/dialogs/timeserieseditordialog.h"
#include "ui/editors/comprehensiveeditorregistry.h"
#include "ui/panels/attributetablepanel.h"
#include "ui/panels/propertiespanel.h"
#include "ui/panels/timeseriestablemodel.h"
#include "ui/widgets/timeserieseditchartview.h"

#include <QAbstractAxis>
#include <QAction>
#include <QApplication>
#include <QAbstractButton>
#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QChart>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QMdiArea>
#include <QPointer>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTest>
#include <QTextDocument>
#include <QTextStream>
#include <QTimer>
#include <QUndoStack>

#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_nodes.h>

#include <functional>

namespace
{

QString outDir()
{
    return QDir(QStringLiteral(UNITS_CHANGE_GUI_OUTPUT)).filePath(QStringLiteral("sweep"));
}

/** One scraped string: where it was seen and its text. */
struct Seen {
    QString surface;
    QString text;
};

QString plain(const QString &text)
{
    if (!Qt::mightBeRichText(text))
        return text;
    QTextDocument doc;
    doc.setHtml(text);
    return doc.toPlainText();
}

void addText(QList<Seen> &out, const QString &surface, const QString &text)
{
    const QString t = plain(text).simplified();
    if (!t.isEmpty())
        out.push_back({surface, t});
}

/** Display and tooltip text of every header and cell of @p model (children included). */
void scrapeModel(QList<Seen> &out, const QString &surface, const QAbstractItemModel *model,
                 const QModelIndex &parent = {})
{
    if (!model)
        return;
    if (!parent.isValid())
        for (int c = 0; c < model->columnCount(); ++c)
            for (int role : {int(Qt::DisplayRole), int(Qt::ToolTipRole)})
                addText(out, surface + QStringLiteral(" header"),
                        model->headerData(c, Qt::Horizontal, role).toString());
    const int rows = qMin(model->rowCount(parent), 500);
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < model->columnCount(parent); ++c) {
            const QModelIndex idx = model->index(r, c, parent);
            for (int role : {int(Qt::DisplayRole), int(Qt::ToolTipRole)})
                addText(out, surface, idx.data(role).toString());
            if (c == 0 && model->hasChildren(idx))
                scrapeModel(out, surface, model, idx);
        }
}

/** A spin box's prefix and suffix, with the start of its tooltip (else its form-row label) to
 *  say which field it is. */
void addAffixes(QList<Seen> &out, const QString &surface, QAbstractSpinBox *box,
                const QString &prefix, const QString &suffix)
{
    const QString affixes = (prefix + QLatin1Char(' ') + suffix).simplified();
    if (affixes.isEmpty())
        return;
    QString field = plain(box->toolTip()).left(60);
    if (field.isEmpty() && box->parentWidget())
        for (auto *form : box->parentWidget()->findChildren<QFormLayout *>())
            if (auto *label = qobject_cast<QLabel *>(form->labelForField(box)))
                field = label->text();
    addText(out, surface, affixes + QStringLiteral(" | ") + field);
}

/** A stacked page's name: its object name, else the class of the page widget it wraps. */
QString pageName(QWidget *page, int index)
{
    if (!page->objectName().isEmpty() && !page->objectName().startsWith(QLatin1String("qt_")))
        return page->objectName();
    for (QWidget *w : page->findChildren<QWidget *>()) {
        const QString cls = QString::fromLatin1(w->metaObject()->className());
        if (cls.endsWith(QLatin1String("Page")))
            return cls.section(QStringLiteral("::"), -1);
    }
    return QStringLiteral("page %1").arg(index);
}

/** Every string a user can read in @p root: labels, buttons, titles, suffixes, item views. */
void scrapeWidget(QList<Seen> &out, const QString &surface, QWidget *root)
{
    if (!root)
        return;
    QList<QWidget *> widgets = root->findChildren<QWidget *>();
    widgets.prepend(root);
    for (QWidget *w : widgets) {
        if (!w->isVisibleTo(root->window()) && w != root)
            continue;
        addText(out, surface, w->toolTip());
        if (auto *l = qobject_cast<QLabel *>(w))
            addText(out, surface, l->text());
        else if (auto *b = qobject_cast<QAbstractButton *>(w))
            addText(out, surface, b->text());
        else if (auto *g = qobject_cast<QGroupBox *>(w))
            addText(out, surface, g->title());
        else if (auto *s = qobject_cast<QDoubleSpinBox *>(w))
            addAffixes(out, surface, s, s->prefix(), s->suffix());
        else if (auto *s = qobject_cast<QSpinBox *>(w))
            addAffixes(out, surface, s, s->prefix(), s->suffix());
        else if (auto *e = qobject_cast<QLineEdit *>(w))
            addText(out, surface, e->placeholderText());
        else if (auto *c = qobject_cast<QComboBox *>(w))
            addText(out, surface, c->currentText());
        else if (auto *t = qobject_cast<QTabWidget *>(w))
            for (int i = 0; i < t->count(); ++i)
                addText(out, surface, t->tabText(i));
        if (auto *v = qobject_cast<QAbstractItemView *>(w))
            scrapeModel(out, surface, v->model());
    }
}

/** A page container: a tab widget, or a stacked widget that is not a tab widget's own. */
bool isPageContainer(const QWidget *w)
{
    if (qobject_cast<const QTabWidget *>(w))
        return true;
    auto *stack = qobject_cast<const QStackedWidget *>(w);
    return stack && !qobject_cast<const QTabWidget *>(stack->parentWidget());
}

/** Show each page of every container directly inside @p scope (none in between) in turn, scrape
 *  the page, then do the same inside it, so a tab on a hidden stacked page is seen too. */
void cyclePages(QList<Seen> &out, const QString &surface, QWidget *scope)
{
    for (QWidget *c : scope->findChildren<QWidget *>()) {
        if (!isPageContainer(c))
            continue;
        bool nested = false;
        for (QWidget *p = c->parentWidget(); p && p != scope; p = p->parentWidget())
            nested = nested || isPageContainer(p);
        if (nested)
            continue;
        auto *tabs = qobject_cast<QTabWidget *>(c);
        auto *stack = qobject_cast<QStackedWidget *>(c);
        const int count = tabs ? tabs->count() : stack->count();
        const int keep = tabs ? tabs->currentIndex() : stack->currentIndex();
        for (int i = 0; i < count; ++i) {
            tabs ? tabs->setCurrentIndex(i) : stack->setCurrentIndex(i);
            QCoreApplication::processEvents();
            QWidget *page = tabs ? tabs->widget(i) : stack->widget(i);
            const QString label =
                surface + QStringLiteral(" / ") + (tabs ? tabs->tabText(i) : pageName(page, i));
            scrapeWidget(out, label, page);
            cyclePages(out, label, page);
        }
        tabs ? tabs->setCurrentIndex(keep) : stack->setCurrentIndex(keep);
    }
}

/** scrapeWidget on @p dialog as shown, then every page of it (cyclePages). */
void scrapePages(QList<Seen> &out, const QString &surface, QWidget *dialog)
{
    scrapeWidget(out, surface, dialog);
    cyclePages(out, surface, dialog);
}

/** Trigger @p action, which runs a modal dialog; scrape that dialog's pages, then reject it.
 *  @return Whether a modal dialog appeared. */
bool scrapeModal(QList<Seen> &out, const QString &surface, QAction *action)
{
    bool seen = false;
    std::function<void(int)> poll = [&](int attempts) {
        auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dlg) {
            if (attempts > 0)
                QTimer::singleShot(20, qApp, [&poll, attempts] { poll(attempts - 1); });
            return;
        }
        scrapePages(out, surface, dlg);
        seen = true;
        dlg->reject();
    };
    QTimer::singleShot(20, qApp, [&poll] { poll(250); });
    action->trigger();
    return seen;
}

/** Visible top-level dialogs. */
QList<QDialog *> visibleDialogs()
{
    QList<QDialog *> out;
    for (QWidget *w : QApplication::topLevelWidgets())
        if (auto *d = qobject_cast<QDialog *>(w); d && d->isVisible())
            out << d;
    return out;
}

/** Unit tokens of each family, and the flow-unit names. */
const QStringList kUsTokens = {"ft",     "ft²",  "ft2", "ft³",   "ft3", "ft/s",  "in/hr",
                               "in/day", "(in)", "ac",  "acres", "°F",  "deg F", "mph"};
const QStringList kSiTokens = {"m",     "m²",     "m2", "m³",       "m3", "m/s",   "mm",
                               "mm/hr", "mm/day", "ha", "hectares", "°C", "deg C", "km/hr"};
const QStringList kFlowNames = {"CFS", "GPM", "MGD", "CMS", "LPS", "MLD"};

/** The unit tokens in @p text ("in" only as "(in)" or "in/…", since it is also a word; nothing
 *  next to ':', so "h:mm:ss" is a time format, not millimetres). */
QStringList unitTokens(const QString &text)
{
    static const QRegularExpression re(QStringLiteral(
        "(?<![\\p{L}\\p{N}'’:])(ft³/s|m³/s|ft/s|m/s|in/hr|mm/hr|in/day|mm/day|km/hr|ft²|m²|ft³|"
        "m³|ft2|m2|ft3|m3|ft|mm|ha|ac|acres|hectares|°F|°C|deg F|deg C|mph|CFS|GPM|MGD|CMS|LPS|"
        "MLD|m|\\(in\\))(?![\\p{L}\\p{N}²³:])"));
    QStringList out;
    for (auto it = re.globalMatch(text); it.hasNext();)
        out << it.next().captured(1);
    return out;
}

/** Why @p token is wrong under @p flowUnits, or empty when it fits. */
QString offence(const QString &token, int flowUnits)
{
    const bool si = flowUnits >= swmm_CMS;
    const QString flowName = kFlowNames.value(flowUnits);
    if (kFlowNames.contains(token))
        return token == flowName ? QString()
                                 : QStringLiteral("flow unit %1 under %2").arg(token, flowName);
    if (token == QStringLiteral("ft³/s"))
        return flowUnits == swmm_CFS ? QString() : QStringLiteral("ft³/s under %1").arg(flowName);
    if (token == QStringLiteral("m³/s"))
        return flowUnits == swmm_CMS ? QString() : QStringLiteral("m³/s under %1").arg(flowName);
    if (si && kUsTokens.contains(token))
        return QStringLiteral("US %1 in an SI project").arg(token);
    if (!si && kSiTokens.contains(token))
        return QStringLiteral("SI %1 in a US project").arg(token);
    return {};
}

/** Allowlist rows: surface prefix <TAB> text substring <TAB> reason. */
QList<QPair<QString, QString>> allowlist()
{
    QList<QPair<QString, QString>> rows;
    QFile f(QDir(QStringLiteral(UNITS_AUDIT_DATA)).filePath("surface_sweep_allowlist.tsv"));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return rows;
    QTextStream in(&f);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.startsWith('#') || line.trimmed().isEmpty())
            continue;
        const QStringList parts = line.split('\t');
        if (parts.size() >= 2)
            rows.push_back({parts[0], parts[1]});
    }
    return rows;
}

} // namespace

class TestUnitsSurfaceSweep : public QObject
{
    Q_OBJECT

    SWMMVis *m_win = nullptr;
    SWMMVisProjectWindow *m_project = nullptr;
    QStringList m_offenders;
    QPointer<ProfilePlotWidget> m_profile; ///< the 1D profile dock, swept while set

    /** Write the offenders to @p name under the sweep folder and fail if there are any. */
    void reportOffenders(const QString &name)
    {
        QFile f(QDir(outDir()).filePath(name));
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        QTextStream(&f) << "# step\tsurface\twhy\ttext\n" << m_offenders.join('\n') << '\n';
        QVERIFY2(m_offenders.isEmpty(),
                 qPrintable(QStringLiteral("%1 stale unit labels (all in %2):\n%3")
                                .arg(m_offenders.size())
                                .arg(f.fileName())
                                .arg(m_offenders.mid(0, 40).join('\n'))));
    }

    /** Copy the sweep fixture to @p name in the output folder; empty on failure. */
    static QString stageFixture(const QString &name)
    {
        const QString out = QStringLiteral(UNITS_CHANGE_GUI_OUTPUT);
        QDir().mkpath(out);
        const QString inp = QDir(out).filePath(name);
        QFile::remove(inp);
        if (!QFile::copy(QDir(QStringLiteral(UNITS_CHANGE_GUI_DATA))
                             .filePath(QStringLiteral("cms_surface_sweep.inp")),
                         inp))
            return {};
        QFile(inp).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup |
                                  QFile::ReadOther);
        return inp;
    }

    /** Select one object so the Properties panel shows it. */
    void select(SWMMObjectRef::ObjectType type, const QString &name)
    {
        m_project->selectionManager()->select(QSet<SWMMObjectRef>{{type, name}},
                                              SelectionManager::Replace);
        QTest::qWait(80); // a real event loop replaces the adapters
    }

    /** Scrape every surface for the project's current units; record offenders. */
    void sweep(const QString &step)
    {
        const int flowUnits = m_project->unitSystem()->flowUnits();
        QList<Seen> seen;
        auto *panel = m_win->findChild<PropertiesPanel *>();
        auto *table = m_win->findChild<AttributeTablePanel *>();
        QVERIFY(panel);
        QVERIFY(table);

        const QList<QPair<SWMMObjectRef::ObjectType, QString>> objects = {
            {SWMMObjectRef::Node, "J1"},       {SWMMObjectRef::Node, "O1"},
            {SWMMObjectRef::Node, "ST1"},      {SWMMObjectRef::Link, "C1"},
            {SWMMObjectRef::Link, "W1"},       {SWMMObjectRef::Subcatchment, "S1"},
            {SWMMObjectRef::RainGage, "RG1"},  {SWMMObjectRef::Aquifer, "AQ1"},
            {SWMMObjectRef::TimeSeries, "TS1"}};
        for (const auto &[type, name] : objects) {
            select(type, name);
            scrapeWidget(seen, QStringLiteral("Properties %1").arg(name), panel);
        }

        auto *layer = m_project->modelLayer();
        const QList<QPair<int, QString>> categories = {
            {SWMMModelLayer::CatJunctions, "Junctions"},
            {SWMMModelLayer::CatOutfalls, "Outfalls"},
            {SWMMModelLayer::CatStorage, "Storage"},
            {SWMMModelLayer::CatConduits, "Conduits"},
            {SWMMModelLayer::CatWeirs, "Weirs"},
            {SWMMModelLayer::CatSubcatchments, "Subcatchments"},
            {SWMMModelLayer::CatRainGages, "Rain Gages"}};
        for (const auto &[category, name] : categories) {
            table->showModelCategory(layer, category);
            QTest::qWait(30);
            scrapeWidget(seen, QStringLiteral("Attribute Table %1").arg(name), table);
        }

        auto *registry = qobject_cast<openswmmvis::timeseries::TimeseriesRegistry *>(
            layer->ensureTimeseriesRegistry());
        QVERIFY(registry);
        for (const QString series : {QStringLiteral("TS1"), QStringLiteral("QTS")}) {
            QUndoStack stack;
            openswmmvis::ui::TimeseriesEditorDialog dialog(registry, &stack,
                                                           registry->findByName(series));
            const QString surface = QStringLiteral("Time Series Editor %1").arg(series);
            scrapeModel(seen, surface, dialog.tableModel());
            for (auto *axis : dialog.chartView()->chart()->axes())
                addText(seen, surface + QStringLiteral(" axis"), axis->titleText());
        }

        // The 1D profile: a dock, so it stays open through the change; its titles follow.
        if (m_profile) {
            const QString text = m_profile->accessibleSummary();
            const QString unit = QStringLiteral("(%1)").arg(m_project->unitSystem()->lengthLabel());
            QVERIFY2(text.contains(unit), qPrintable(step + QStringLiteral(": ") + text));
            addText(seen, QStringLiteral("Profile"), text);
        }

        // Every data-object editor, opened in browse mode (modeless), each page in turn.
        const auto &editors = ComprehensiveEditorRegistry::instance();
        for (int cat = 0; cat < SWMMModelLayer::NumDataCategories; ++cat) {
            const auto *entry = editors.find(SWMMModelLayer::DataCategory(cat));
            if (!entry || !entry->openBrowse)
                continue;
            const auto before = visibleDialogs();
            entry->openBrowse(layer, nullptr, m_win);
            QTest::qWait(50);
            for (QDialog *dlg : visibleDialogs()) {
                if (before.contains(dlg))
                    continue;
                scrapePages(seen, QStringLiteral("Editor %1").arg(entry->editorTitle), dlg);
                dlg->close();
            }
        }

        // The modal Simulation Options and Climatology dialogs, from their menu actions.
        for (const char *action : {"actionOptions", "actionTemperature"}) {
            auto *a = m_win->findChild<QAction *>(QLatin1String(action));
            QVERIFY2(a, action);
            QVERIFY2(scrapeModal(seen, QString::fromLatin1(action), a), action);
        }

        // Record everything seen, then the offenders not on the allowlist.
        QDir().mkpath(outDir());
        QFile f(QDir(outDir()).filePath(step + QStringLiteral(".tsv")));
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        QTextStream ts(&f);
        ts << "# flow units " << kFlowNames.value(flowUnits) << ", offsets "
           << (m_project->isElevationOffsetMode() ? "ELEVATION" : "DEPTH") << '\n';
        const auto allowed = allowlist();
        for (const Seen &s : seen) {
            ts << s.surface << '\t' << s.text << '\n';
            for (const QString &token : unitTokens(s.text)) {
                const QString why = offence(token, flowUnits);
                if (why.isEmpty())
                    continue;
                const bool ok = std::any_of(allowed.begin(), allowed.end(), [&](const auto &a) {
                    return s.surface.startsWith(a.first) && s.text.contains(a.second);
                });
                if (!ok)
                    m_offenders
                        << QStringLiteral("%1\t%2\t%3\t%4").arg(step, s.surface, why, s.text);
            }
        }
    }

private slots:
    void initTestCase()
    {
        const QString inp = stageFixture(QStringLiteral("cms_surface_sweep_gui.inp"));
        QVERIFY(!inp.isEmpty());
        m_win = new SWMMVis(nullptr);
        m_win->resize(1400, 900);
        m_win->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_win));
        QVERIFY(QMetaObject::invokeMethod(m_win, "openSingleINP", Q_ARG(QString, inp)));
        QTRY_VERIFY_WITH_TIMEOUT(m_win->findChild<SWMMVisProjectWindow *>() &&
                                     m_win->findChild<SWMMVisProjectWindow *>()->modelLayer(),
                                 20000);
        QTest::qWait(1500);
        m_project = m_win->findChild<SWMMVisProjectWindow *>();
        QCOMPARE(m_project->unitSystem()->flowUnits(), swmm_CMS);
    }

    /** All six flow units in turn (SI → US → US → US → SI → SI → SI), then ELEVATION offsets. */
    void everySurfaceShowsTheProjectsUnits()
    {
        SWMM_Engine engine = m_project->modelLayer()->engine();
        ProfileRouter::Path path;
        path.nodes = {swmm_node_index(engine, "J1"), swmm_node_index(engine, "O1")};
        path.linkIds = {swmm_link_index(engine, "C1")};
        QVERIFY(QMetaObject::invokeMethod(m_win, "openProfilePlotFor", Qt::DirectConnection,
                                          Q_ARG(ProfileRouter::Path, path)));
        QTRY_VERIFY((m_profile = m_win->findChild<ProfilePlotWidget *>()) != nullptr);
        sweep(QStringLiteral("01_CMS"));
        const QList<QPair<int, QString>> steps = {{swmm_CFS, "02_CFS"}, {swmm_GPM, "03_GPM"},
                                                  {swmm_MGD, "04_MGD"}, {swmm_LPS, "05_LPS"},
                                                  {swmm_MLD, "06_MLD"}, {swmm_CMS, "07_CMS"}};
        for (const auto &[units, step] : steps) {
            QString err;
            QVERIFY2(m_project->applyFlowUnitsChange(
                         units, SWMMVisProjectWindow::OptionChange::Convert, &err),
                     qPrintable(err));
            QTest::qWait(100);
            sweep(step);
        }
        QVERIFY(
            m_project->applyOffsetModeChange(true, SWMMVisProjectWindow::OptionChange::Convert));
        QTest::qWait(100);
        sweep(QStringLiteral("08_CMS_ELEVATION"));
        m_profile = nullptr; // the next case has two projects; the profile belongs to the first
        reportOffenders(QStringLiteral("offenders.tsv"));
    }

    /** L8: with two projects in different units open, the shared panels and the editors show
     *  the active project's units, after each switch. */
    void surfacesFollowTheActiveProject()
    {
        m_offenders.clear();
        SWMMVisProjectWindow *a = m_project;
        const QString inp = stageFixture(QStringLiteral("cms_surface_sweep_gui_b.inp"));
        QVERIFY(!inp.isEmpty());
        QVERIFY(QMetaObject::invokeMethod(m_win, "openSingleINP", Q_ARG(QString, inp)));
        SWMMVisProjectWindow *b = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                for (auto *w : m_win->findChildren<SWMMVisProjectWindow *>())
                    if (w != a && w->modelLayer())
                        b = w;
                return b != nullptr;
            }(),
            20000);
        QTest::qWait(1500);
        auto *mdi = m_win->findChild<QMdiArea *>(QStringLiteral("mdiAreaCentral"));
        QVERIFY(mdi);
        const auto activate = [&](SWMMVisProjectWindow *w) {
            mdi->setActiveSubWindow(w);
            QTest::qWait(200);
            m_project = w;
        };
        activate(b);
        QString err;
        QVERIFY2(
            b->applyFlowUnitsChange(swmm_CFS, SWMMVisProjectWindow::OptionChange::Convert, &err),
            qPrintable(err));
        QTest::qWait(100);
        sweep(QStringLiteral("09_B_CFS_active"));
        activate(a);
        QCOMPARE(a->unitSystem()->flowUnits(), swmm_CMS);
        sweep(QStringLiteral("10_A_CMS_active"));
        activate(b);
        sweep(QStringLiteral("11_B_CFS_active_again"));
        reportOffenders(QStringLiteral("offenders_two_projects.tsv"));
    }

    void cleanupTestCase()
    {
        // Deleting SWMMVis directly crashes in a status-bar units slot during teardown
        // (test_linkendpointproperties); hide it and let the process reclaim it.
        if (m_win)
            m_win->hide();
    }
};

QTEST_MAIN(TestUnitsSurfaceSweep)
#include "test_units_surface_sweep.moc"
