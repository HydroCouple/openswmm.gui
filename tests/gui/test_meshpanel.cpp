/**
 * @file test_meshpanel.cpp
 * @brief The meshing panel's pages: every control of the earlier dialog is still reachable.
 *
 * Phase 5 of MESH_SIZE_ZONES_RIVER_QUADS_AND_DIALOG_REDESIGN_PLAN_2026-12-20 moves the mesh
 * dialog's controls onto new pages. `recordControls` lists every input control, the page it is
 * on and whether it shows there once the page's collapsible parts are open, in
 * SWMMVIS_MESH_PANEL_OUTPUT/controls_<tag>.tsv (tag from SWMMVIS_MESH_PANEL_TAG, "current" by
 * default). The phase 4 dialog's list (recorded by this test at its first commit, when the
 * dialog had tabs: "tab / page") is kept as data/mesh_panel_controls_phase4.tsv;
 * `everyControlIsReachable` checks the panel against it.
 */
#include "core/preferencesmanager.h"
#include "core/unitsystem.h"
#include "layers/swmmmodellayer.h"
#include "map/spatialreferencesystem.h"
#include "map/mapcanvas.h"
#include "project/openswmmvisworkspace.h"
#include "swmmvisprojectwindow.h"
#include "ui/dialogs/meshgenerationdialog.h"
#include "ui/widgets/corridorsourceswidget.h"
#include "ui/widgets/meshconstraintpreviewwidget.h"
#include "ui/widgets/meshconstraintsourceswidget.h"
#include "ui/widgets/meshregiondefaultswidget.h"
#include "ui/widgets/meshresolutionwidget.h"
#include "ui/widgets/meshrunlogwidget.h"
#include "ui/models/meshrecipemodel.h"
#include "mesh/meshresolution.h"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFormLayout>
#include <QPromise>
#include <QPushButton>
#include <QScopeGuard>
#include <QLabel>
#include <QPainter>
#include <QImage>
#include <QLineEdit>
#include <QSettings>
#include <QStackedWidget>
#include <QTabBar>
#include <QTableView>
#include <QTest>
#include <QTextStream>
#include <QToolButton>
#include <QTreeWidget>

#include <cmath>

namespace {

QString fixturePath()
{
    return QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral(".")))
        .filePath(QStringLiteral("typed_selection_fixture.inp"));
}

QDir outputRoot()
{
    const QString root = qEnvironmentVariable(
        "SWMMVIS_MESH_PANEL_OUTPUT", QDir::current().filePath(QStringLiteral("mesh_panel_output")));
    QDir().mkpath(root);
    return QDir(root);
}

QString runTag()
{
    const QString tag = qEnvironmentVariable("SWMMVIS_MESH_PANEL_TAG");
    return tag.isEmpty() ? QStringLiteral("current") : tag;
}

/** @brief One input control of the dialog. */
struct Control {
    QWidget *widget = nullptr;
    QString key;  ///< Object name, else "Class: label text".
    QString page; ///< Tab and settings page it sits on.
    bool shown = false;
};

/** @brief The text that names an unnamed control: its form label, or its own text. */
QString labelOf(QWidget *w)
{
    if (auto *button = qobject_cast<QAbstractButton *>(w); button && !button->text().isEmpty())
        return button->text();
    for (QWidget *p = w->parentWidget(); p; p = p->parentWidget())
        if (auto *form = qobject_cast<QFormLayout *>(p->layout()))
            for (QWidget *field = w; field && field != p; field = field->parentWidget())
                if (auto *label = qobject_cast<QLabel *>(form->labelForField(field)))
                    return label->text();
    return w->toolTip().section('\n', 0, 0).left(60);
}

/**
 * @brief Every input control of @p dialog outside the compound editors (corridor, source limits,
 * region table, preview, run log), which move as a whole.
 */
QVector<Control> inputControls(QDialog &dialog)
{
    QList<QWidget *> compound;
    for (auto *w : dialog.findChildren<CorridorSourcesWidget *>())
        compound << w;
    for (auto *w : dialog.findChildren<MeshConstraintSourcesWidget *>())
        compound << w;
    for (auto *w : dialog.findChildren<MeshRegionDefaultsWidget *>())
        compound << w;
    for (auto *w : dialog.findChildren<MeshConstraintPreviewWidget *>())
        compound << w;
    // MeshRunLogWidget has no Q_OBJECT: find it by class name.
    for (auto *w : dialog.findChildren<QWidget *>())
        if (dynamic_cast<MeshRunLogWidget *>(w))
            compound << w;
    QVector<Control> controls;
    for (QWidget *w : dialog.findChildren<QWidget *>()) {
        const bool input = qobject_cast<QAbstractSpinBox *>(w) || qobject_cast<QComboBox *>(w) ||
                           qobject_cast<QAbstractButton *>(w) || qobject_cast<QLineEdit *>(w) ||
                           qobject_cast<QTableView *>(w);
        if (!input || qobject_cast<QTreeWidget *>(w))
            continue;
        QWidget *parent = w->parentWidget();
        if (qobject_cast<QAbstractSpinBox *>(parent) || qobject_cast<QComboBox *>(parent) ||
            qobject_cast<QTabBar *>(parent) || qobject_cast<QDockWidget *>(parent) ||
            qobject_cast<QAbstractItemView *>(parent) ||
            qobject_cast<QAbstractItemView *>(parent ? parent->parentWidget() : nullptr))
            continue;
        if (std::any_of(compound.begin(), compound.end(),
                        [w](QWidget *c) { return c->isAncestorOf(w); }))
            continue;
        // Collapsible-part toggles are page structure, not settings.
        if (auto *tool = qobject_cast<QToolButton *>(w); tool && tool->arrowType() != Qt::NoArrow)
            continue;
        Control c;
        c.widget = w;
        c.key = w->objectName().isEmpty()
                    ? QStringLiteral("%1: %2").arg(QString::fromLatin1(w->metaObject()->className()),
                                                   labelOf(w))
                    : w->objectName();
        controls.append(c);
    }
    for (QWidget *w : compound) {
        Control c;
        c.widget = w;
        c.key = dynamic_cast<MeshRunLogWidget *>(w)
                    ? QStringLiteral("MeshRunLogWidget")
                    : QString::fromLatin1(w->metaObject()->className());
        controls.append(c);
    }
    return controls;
}

/** @brief Open every collapsible part (arrow toggles) inside @p root. */
void openSections(QWidget *root)
{
    for (auto *tool : root->findChildren<QToolButton *>())
        if (tool->isCheckable() && tool->arrowType() != Qt::NoArrow && !tool->isChecked())
            tool->setChecked(true);
}

/**
 * @brief Show @p dialog, open every collapsible part, visit each page and record where each input
 * control is and whether it shows there. Controls outside every page are "Footer".
 */
QVector<Control> placeControls(QDialog &dialog)
{
    dialog.resize(940, 700);
    dialog.show();
    QVector<Control> controls = inputControls(dialog);
    if (!QTest::qWaitForWindowExposed(&dialog))
        return {};
    openSections(&dialog);
    auto *categories = dialog.findChild<QTreeWidget *>(QStringLiteral("meshSettingsCategories"));
    auto *pages = dialog.findChild<QStackedWidget *>(QStringLiteral("meshSettingsPages"));
    if (!categories || !pages)
        return {};
    const auto visit = [&](const QString &where, QWidget *root) {
        QCoreApplication::processEvents();
        for (Control &c : controls)
            if (c.page.isEmpty() && (root == c.widget || root->isAncestorOf(c.widget))) {
                c.page = where;
                c.shown = c.widget->isVisibleTo(&dialog);
            }
    };
    for (int p = 0; p < pages->count(); ++p) {
        categories->setCurrentItem(categories->topLevelItem(p));
        visit(categories->topLevelItem(p)->text(0), pages->widget(p));
    }
    visit(QStringLiteral("Footer"), &dialog);
    return controls;
}

/** @brief Write @p controls, sorted by page, to @p name in the output folder. */
bool writeControls(QVector<Control> controls, const QString &name)
{
    QFile file(outputRoot().filePath(name));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return false;
    QTextStream out(&file);
    out << "control\tpage\tshown\n";
    std::sort(controls.begin(), controls.end(), [](const Control &a, const Control &b) {
        return a.page == b.page ? a.key < b.key : a.page < b.page;
    });
    for (const Control &c : std::as_const(controls))
        out << c.key << '\t' << c.page << '\t' << (c.shown ? "yes" : "no") << '\n';
    return true;
}

} // namespace

class TestMeshPanel : public QObject
{
    Q_OBJECT

    OpenSWMMVisWorkspace *m_workspace = nullptr;
    SWMMVisProjectWindow *m_window = nullptr;

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
        QCoreApplication::setApplicationName(QStringLiteral("meshpanel-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           outputRoot().filePath(QStringLiteral("settings")));
        PreferencesManager::instance()->setTwoDDefaults(PreferencesManager::TwoDDefaults{});
        m_workspace = OpenSWMMVisWorkspace::newInstance(QString(), nullptr);
        QVERIFY(m_workspace);
        m_window = new SWMMVisProjectWindow(m_workspace, fixturePath(), nullptr);
        QList<QString> warnings, errors;
        QVERIFY2(m_window->loadModel(warnings, errors), qPrintable(errors.join('\n')));
        UnitSystem::setActiveProject(m_window->unitSystem());
    }

    void cleanupTestCase()
    {
        UnitSystem::setActiveProject(nullptr);
        delete m_window;
        delete m_workspace;
    }

    /**
     * @brief List every input control, where it sits and whether it shows there, for a new recipe
     * (no saved options). Written to controls_<tag>.tsv.
     */
    void recordControls()
    {
        m_window->setMeshGenerationOptions({});
        MeshGenerationDialog dialog(m_window, m_window);
        const QVector<Control> controls = placeControls(dialog);
        QVERIFY(controls.size() > 50);
        QVERIFY(writeControls(controls, QStringLiteral("controls_%1.tsv").arg(runTag())));
    }

    /**
     * @brief Every control of the phase 4 dialog (data/mesh_panel_controls_phase4.tsv) is on a
     * page of the panel, and each one that showed on its page then shows on its page now, once
     * the page's Advanced section is open. Writes controls_map.tsv: control, old page, new page.
     */
    void everyControlIsReachable()
    {
        QFile baseline(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA"))
                           .filePath(QStringLiteral("mesh_panel_controls_phase4.tsv")));
        QVERIFY(baseline.open(QIODevice::ReadOnly | QIODevice::Text));
        m_window->setMeshGenerationOptions({});
        MeshGenerationDialog dialog(m_window, m_window);
        const QVector<Control> controls = placeControls(dialog);
        QHash<QString, Control> now;
        for (const Control &c : controls)
            now.insert(c.key, c);
        QFile map(outputRoot().filePath(QStringLiteral("controls_map.tsv")));
        QVERIFY(map.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        QTextStream out(&map);
        out << "control\told page\tnew page\tshown before\tshown now\n";
        QStringList missing, hidden;
        int count = 0;
        baseline.readLine(); // header
        while (!baseline.atEnd()) {
            const QStringList fields = QString::fromUtf8(baseline.readLine()).trimmed().split('\t');
            if (fields.size() < 3)
                continue;
            ++count;
            const bool shownBefore = fields[2] == QLatin1String("yes");
            const auto it = now.constFind(fields[0]);
            if (it == now.constEnd() || it->page.isEmpty()) {
                missing << fields[0];
                continue;
            }
            out << fields[0] << '\t' << fields[1] << '\t' << it->page << '\t'
                << (shownBefore ? "yes" : "no") << '\t' << (it->shown ? "yes" : "no") << '\n';
            // The footer stays the footer; every other control is on a page.
            if ((fields[1] == QLatin1String("Footer")) != (it->page == QLatin1String("Footer")))
                missing << fields[0] + " (now " + it->page + ")";
            if (shownBefore && !it->shown)
                hidden << fields[0] + " (" + it->page + ")";
        }
        QCOMPARE(count, 84);
        QVERIFY2(missing.isEmpty(), qPrintable("Not on a page: " + missing.join(", ")));
        QVERIFY2(hidden.isEmpty(), qPrintable("Not shown on its page: " + hidden.join(", ")));
    }

    /**
     * @brief Pictures of every page at a side-panel size, with Advanced closed and then open:
     * pages/<n>_<page>.png and pages/<n>_<page>_advanced.png, for review and the manual.
     */
    void pagePictures()
    {
        m_window->setMeshGenerationOptions({});
        MeshGenerationDialog dialog(m_window, m_window);
        dialog.resize(560, 820);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto *categories = dialog.findChild<QTreeWidget *>(QStringLiteral("meshSettingsCategories"));
        QVERIFY(categories);
        QDir root = outputRoot();
        root.mkpath(QStringLiteral("pages"));
        const auto save = [&](int i, const QString &suffix) {
            QCoreApplication::processEvents();
            QString name = categories->topLevelItem(i)->text(0).toLower().replace(' ', '_');
            return dialog.grab().save(
                root.filePath(QStringLiteral("pages/%1_%2%3.png").arg(i + 1).arg(name, suffix)));
        };
        for (int i = 0; i < categories->topLevelItemCount(); ++i) {
            categories->setCurrentItem(categories->topLevelItem(i));
            QVERIFY(save(i, QString()));
        }
        openSections(&dialog);
        for (int i = 0; i < categories->topLevelItemCount(); ++i) {
            categories->setCurrentItem(categories->topLevelItem(i));
            QVERIFY(save(i, QStringLiteral("_advanced")));
        }
    }

    /**
     * The cell estimate against the mesh it estimates, on three example models under both sizing
     * rules, with a 28 degree minimum angle and no terrain fitting on either side. Sizes follow each mesh area: about 3,000
     * (then 12,000) cells at the largest size, a quarter of it at features. Each pair is written to
     * estimate_band.tsv; the models' working copies (and their caches) to models/.
     */
    void estimateMatchesTheMesh()
    {
        using Sizing = mesh::ResolutionSettings::Sizing;
        struct Model {
            const char *name, *folder, *inp;
            bool subcatchmentArea;
            int epsg; ///< A planar CRS in the model's length unit (the .inp files carry none).
        };
        const Model models[] = {
            {"channel", "channel_burn_boundary", "channel_burn_boundary.inp", false, 3857},
            {"bellinge", "bellinge_2d", "BellingeSWMM_v021_nopervious.inp", true, 25832},
            {"site_drainage", "site_drainage", "site_drainage_model.inp", true, 2264}};
        const QDir examples(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                                .absoluteFilePath(QStringLiteral("../../../examples")));
        const auto runSync = [](MeshGenerationDialog::PipelineInputs in) {
            QPromise<MeshGenerationDialog::PipelineResult> promise;
            auto future = promise.future();
            promise.start();
            MeshGenerationDialog::runMeshPipeline(promise, std::move(in));
            promise.finish();
            return future.resultCount() > 0 ? future.result()
                                            : MeshGenerationDialog::PipelineResult{};
        };
        QFile file(outputRoot().filePath(QStringLiteral("estimate_band.tsv")));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream tsv(&file);
        tsv << "model\tsizing\tfeature_m\tlargest_m\tsquares\tinput_vertices\tfield_cells\t"
               "edge_cells\testimate\tgenerated\testimate_over_generated\n";
        const auto restore = qScopeGuard([this] { UnitSystem::setActiveProject(m_window->unitSystem()); });
        QStringList outside; // pairs outside the stated band
        for (const Model &m : models) {
            const QDir dir(outputRoot().filePath(QStringLiteral("models/") + m.name));
            QVERIFY(QDir().mkpath(dir.path()));
            QFile::remove(dir.filePath(m.inp));
            QVERIFY(QFile::copy(examples.filePath(QString(m.folder) + "/" + m.inp),
                                dir.filePath(m.inp)));
            SWMMVisProjectWindow window(m_workspace, dir.filePath(m.inp), nullptr);
            QList<QString> warnings, errors;
            QVERIFY2(window.loadModel(warnings, errors), qPrintable(errors.join('\n')));
            window.modelLayer()->setSRS(
                new SpatialReferenceSystem(QStringLiteral("EPSG"), m.epsg, window.modelLayer()), true);
            UnitSystem::setActiveProject(window.unitSystem());
            MeshGenerationDialog dialog(&window, nullptr);
            if (m.subcatchmentArea)
                QVERIFY(dialog.m_recipe->setUse(
                    dialog.m_recipe->rowOf(MeshRecipeModel::kSubcatchments),
                    MeshRecipeModel::Use::MeshArea));
            MeshGenerationDialog::PipelineInputs in;
            QString error;
            QVERIFY2(dialog.collectInputs(&in, &error, true), qPrintable(error));
            // The mesh area's size, roughly: its polygons, or (model extent) the nodes' box.
            double area = 0;
            for (const QPolygonF &d : std::as_const(in.domains)) {
                double twice = 0;
                for (qsizetype k = 0; k < d.size(); ++k)
                    twice += d[k].x() * d[(k + 1) % d.size()].y() - d[(k + 1) % d.size()].x() * d[k].y();
                area += std::abs(twice) / 2;
            }
            if (area == 0) {
                QPolygonF nodes;
                for (const auto &node : std::as_const(in.candidateNodes))
                    nodes << node.xy;
                area = nodes.boundingRect().width() * nodes.boundingRect().height();
            }
            area *= in.meshLinearUnitToSI * in.meshLinearUnitToSI;
            QVERIFY(area > 0);
            for (const int target : {3000, 12000})
            for (const Sizing sizing : {Sizing::Legacy, Sizing::Verified}) {
                const double largest = std::sqrt(area / (0.4330127018922193 * target));
                auto settings = dialog.m_resolutionWidget->settings();
                settings.sizing = sizing;
                settings.refineFeatures = true;
                settings.featureM = largest / 4;
                settings.minimumM = largest / 8;
                settings.maximumM = largest;
                settings.terrain = mesh::ResolutionSettings::Terrain::Off;
                dialog.m_resolutionWidget->setSettings(settings);
                QVERIFY2(dialog.collectInputs(&in, &error, true), qPrintable(error));
                // The estimate's stated range (above 28 degrees refinement can cascade).
                in.genOpts.minAngleDeg = 28;
                in.constraintPreviewOnly = false;
                in.dtmPath.clear();
                in.sizePreviewOnly = true;
                const auto preview = runSync(in);
                QVERIFY2(preview.ok && preview.sizePreviewOnly, qPrintable(preview.errorMsg));
                QVERIFY(!preview.sizeSquares.isEmpty());
                QCOMPARE(preview.sizeSquares.size(), preview.sizeSquareSizes.size());
                QVERIFY(preview.sizeSquares.size() <= 20000);
                in.sizePreviewOnly = false;
                const auto mesh = runSync(in);
                QVERIFY2(mesh.ok, qPrintable(mesh.errorMsg));
                const double generated = double(mesh.meshResult.triangles.size());
                QVERIFY(generated > 0);
                const double ratio = preview.estimatedCells / generated;
                {
                    QFile note(dir.filePath(QStringLiteral("summary_%1_%2.txt")
                                                .arg(sizing == Sizing::Legacy ? "legacy" : "verified")
                                                .arg(target)));
                    if (note.open(QIODevice::WriteOnly | QIODevice::Text))
                        note.write(mesh.summary.toUtf8());
                }
                tsv << m.name << '\t' << (sizing == Sizing::Legacy ? "legacy" : "verified")
                    << '\t' << largest / 4 << '\t' << largest << '\t'
                    << preview.sizeSquares.size() << '\t'
                    << preview.metrics["sizePreview"].toObject().value("inputVertices").toInteger()
                    << '\t'
                    << qRound64(preview.metrics["sizePreview"].toObject().value("fieldCells").toDouble())
                    << '\t'
                    << qRound64(preview.metrics["sizePreview"].toObject().value("edgeCells").toDouble())
                    << '\t' << qRound64(preview.estimatedCells)
                    << '\t' << qRound64(generated) << '\t' << ratio << '\n';
                tsv.flush();
                if (std::abs(ratio - 1) > MeshGenerationDialog::kEstimateBandPercent / 100.0)
                    outside << QStringLiteral("%1 %2: estimate %3, generated %4")
                                   .arg(m.name, sizing == Sizing::Legacy ? "legacy" : "verified")
                                   .arg(qRound64(preview.estimatedCells))
                                   .arg(generated);
            }
            dialog.reject();
        }
        QVERIFY2(outside.isEmpty(), qPrintable(outside.join("; ")));
    }

    /**
     * "Preview sizes" on the channel example: squares over the mesh area go on the map with an
     * estimate; a size change redraws them; turning it off takes them off the map. The squares
     * are painted to size_preview.png for review.
     */
    void sizePreviewDrawsSquares()
    {
        const QDir examples(QDir(qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", "."))
                                .absoluteFilePath(QStringLiteral("../../../examples")));
        const QDir dir(outputRoot().filePath(QStringLiteral("models/preview")));
        QVERIFY(QDir().mkpath(dir.path()));
        QFile::remove(dir.filePath("channel_burn_boundary.inp"));
        QVERIFY(QFile::copy(examples.filePath("channel_burn_boundary/channel_burn_boundary.inp"),
                            dir.filePath("channel_burn_boundary.inp")));
        SWMMVisProjectWindow window(m_workspace, dir.filePath("channel_burn_boundary.inp"), nullptr);
        QList<QString> warnings, errors;
        QVERIFY2(window.loadModel(warnings, errors), qPrintable(errors.join('\n')));
        window.modelLayer()->setSRS(
            new SpatialReferenceSystem(QStringLiteral("EPSG"), 3857, window.modelLayer()), true);
        UnitSystem::setActiveProject(window.unitSystem());
        const auto restore = qScopeGuard([this] { UnitSystem::setActiveProject(m_window->unitSystem()); });
        MeshGenerationDialog dialog(&window, nullptr);
        auto settings = dialog.m_resolutionWidget->settings();
        settings.refineFeatures = true;
        settings.featureM = 0.5;
        settings.minimumM = 0.25;
        settings.maximumM = 2;
        dialog.m_resolutionWidget->setSettings(settings);
        dialog.show();
        dialog.m_sizePreviewBtn->setChecked(true);
        QTRY_VERIFY_WITH_TIMEOUT(!dialog.m_sizeWatcher && dialog.m_sizeOverlay, 30000);
        const auto *overlay = dialog.m_sizeOverlay.get();
        QVERIFY(!overlay->squares.isEmpty());
        QCOMPARE(overlay->squares.size(), overlay->colors.size());
        const auto &bound = window.canvas()->overlays();
        QVERIFY(std::find(bound.begin(), bound.end(), overlay) != bound.end());
        const QString first = dialog.m_estimateLabel->text();
        QVERIFY2(first.startsWith(QStringLiteral("About ")), qPrintable(first));
        // Painted with the scene box filling an 800 px image.
        QRectF box;
        for (const QPolygonF &square : overlay->squares)
            box = box.isValid() ? box.united(square.boundingRect()) : square.boundingRect();
        QImage image(800, 800, QImage::Format_ARGB32);
        image.fill(Qt::white);
        {
            QPainter painter(&image);
            const double scale = 780 / std::max(box.width(), box.height());
            overlay->paintOverlay(painter, [&](const QPointF &q) {
                return QPointF(10 + (q.x() - box.left()) * scale, 10 + (q.y() - box.top()) * scale);
            });
        }
        QVERIFY(image.save(outputRoot().filePath(QStringLiteral("size_preview.png"))));
        // A smaller largest cell redraws with more cells.
        settings.maximumM = 1;
        dialog.m_resolutionWidget->setSettings(settings);
        QTRY_VERIFY_WITH_TIMEOUT(!dialog.m_sizeWatcher && dialog.m_estimateLabel->text() != first &&
                                     dialog.m_estimateLabel->text().startsWith("About "),
                                 30000);
        // Off: the squares leave the map (other overlays of the map stay).
        const auto *shown = static_cast<const MapOverlay *>(dialog.m_sizeOverlay.get());
        dialog.m_sizePreviewBtn->setChecked(false);
        QVERIFY(!dialog.m_sizeOverlay);
        QVERIFY(dialog.m_estimateLabel->isHidden());
        const auto &left = window.canvas()->overlays();
        QVERIFY(std::find(left.begin(), left.end(), shown) == left.end());
        dialog.reject();
    }
};

QTEST_MAIN(TestMeshPanel)
#include "test_meshpanel.moc"
