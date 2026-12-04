/**
 * @file      test_stylecontrols.cpp
 * @brief     Tests for stylecontrols.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "core/preferencesmanager.h"
#include "ui/widgets/colorbutton.h"
#include "ui/widgets/colorcelldelegate.h"
#include "ui/widgets/colorrampcombobox.h"
#include "ui/widgets/classificationeditor.h"
#include "ui/dialogs/editors/classificationbindings.h"
#include "ui/dialogs/swmm2dresultsstylepanel.h"
#include "layers/swmm2dresultslayer.h"
#include "render/sublayers/resultscalarsublayer.h"
#include <QMenu>
#include <QTabWidget>
#include <QTreeView>
#include <QPushButton>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QStandardItemModel>
#include <QTableView>
#include "ui/widgets/sunpositionthumb.h"
#include "ui/widgets/labelconfigeditor.h"
#include "ui/dialogs/colorrampeditordialog.h"
#include "ui/dialogs/swmm2dmeshstylepanel.h"
#include "ui/theme/thememanager.h"
#include "layers/swmm2dmeshlayer.h"

#include <QAccessible>
#include <QApplication>
#include <QColorDialog>
#include <QDir>
#include <QFormLayout>
#include <QImage>
#include <QMessageBox>
#include <QPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTimer>
#include <QtTest>

using namespace openswmmvis::ui;

namespace
{
class PanelVariableSource : public IMesh2DSource
{
public:
    /**
     *
     * @brief Report the triangular panel fixture vertex count.
     * @return Three geometry vertices, without reading data.
     *
     */
    int vertexCount() const override { return 3; }
    /**
     *
     * @brief Report the native panel fixture cell count.
     * @return One native cell, including in the quad subclass.
     *
     */
    int triangleCount() const override { return 1; }
    /**
     *
     * @brief Report one synthetic result frame.
     * @return One; individual read stubs do not validate time indices.
     *
     */
    int timeCount() const override { return 1; }
    /**
     *
     * @brief Replace geometry outputs with a flat unit right triangle.
     * @param x Borrowed output three x coordinates in fixture scene units.
     * @param y Borrowed output three y coordinates in matching order.
     * @param z Borrowed output three zero bed elevations.
     * @param t Borrowed output one zero-based triangle (0,1,2).
     * @return Always true on completion; sequential allocations can partially mutate
     * outputs on exception. No output references are retained.
     *
     */
    bool readMeshGeometry(std::vector<double> &x, std::vector<double> &y, std::vector<double> &z,
                          std::vector<std::array<int, 3>> &t) override
    {
        x = {0, 1, 0};
        y = {0, 0, 1};
        z = {0, 0, 0};
        t = {{0, 1, 2}};
        return true;
    }
    /**
     *
     * @brief Replace the panel fixture depth with one zero.
     * @param time Unused report index; not checked against timeCount.
     * @param v Borrowed output replaced by one zero depth in meters.
     * @return Always true unless allocation throws; no retained output reference.
     *
     */
    bool readDepthsAt(int time, std::vector<float> &v) override
    {
        v = {0};
        return true;
    }
    QVector<openswmmvis::io::Mesh2DResultVariable>
    /**
     *
     * @brief Describe two synthetic Nitrate variables used by unit-gating controls.
     * @param warnings Optional unused warning-list pointer, never read or written.
     * @return Owned surface and saturated-groundwater descriptors, one frame each;
     * surface uses known mg/L and groundwater deliberately has unknown empty units.
     * No dataset access or parent/source lifetime transfer occurs.
     *
     */
    faceVariables(QStringList *warnings = nullptr) const override
    {
        using V = openswmmvis::io::Mesh2DResultVariable;
        V a;
        a.dataset = "Mesh2_face_species_conc";
        a.species = "Nitrate";
        a.label = "Surface Nitrate";
        a.units = "mg/L";
        a.unitsKnown = true;
        a.frameCount = 1;
        V b = a;
        b.dataset = "Mesh2_face_gw_sat_species_conc";
        b.domain = V::Domain::Groundwater;
        b.zone = V::Zone::Saturated;
        b.label = "Saturated Nitrate";
        b.units.clear();
        b.unitsKnown = false;
        return {a, b};
    }
    /**
     *
     * @brief Return one zero scalar with domain-dependent availability for panel tests.
     * @param v Borrowed descriptor; Surface selects Valid, all other domains Waterless.
     * Other metadata is not validated.
     * @param time Unused report index, not range checked.
     * @param out Borrowed output replaced by one zero scalar; units follow v metadata.
     * @param status Borrowed output one matching Valid/Waterless status.
     * @return True on completion; sequential allocation failures can leave partial
     * outputs. No retained references, worker activity or dataset IO.
     *
     */
    bool readFaceVariableAt(const openswmmvis::io::Mesh2DResultVariable &v, int time,
                            std::vector<float> &out,
                            std::vector<openswmmvis::io::Mesh2DValueStatus> &status) override
    {
        using V = openswmmvis::io::Mesh2DResultVariable;
        using S = openswmmvis::io::Mesh2DValueStatus;
        out = {0};
        status = {v.domain == V::Domain::Surface ? S::Valid : S::Waterless};
        return true;
    }
};
class PanelQuadVariableSource : public PanelVariableSource
{
public:
    /**
     *
     * @brief Report four vertices for the single native quad fixture.
     * @return Four, while native cell count remains the inherited one.
     *
     */
    int vertexCount() const override { return 4; }
    /**
     *
     * @brief Replace outputs with a flat unit square represented by two display triangles.
     * @param x Borrowed output four x coordinates in fixture scene units.
     * @param y Borrowed output four matching y coordinates.
     * @param z Borrowed output four zero elevations.
     * @param t Borrowed output triangles (0,1,2) and (0,2,3).
     * @return True on ordinary completion; assignments allocate independently and may
     * partially complete on exception. Native cell topology is supplied by readCells.
     *
     */
    bool readMeshGeometry(std::vector<double> &x, std::vector<double> &y, std::vector<double> &z,
                          std::vector<std::array<int, 3>> &t) override
    {
        x = {0, 1, 1, 0};
        y = {0, 0, 1, 1};
        z = {0, 0, 0, 0};
        t = {{0, 1, 2}, {0, 2, 3}};
        return true;
    }
    /**
     *
     * @brief Replace outputs with one native counterclockwise square quad.
     * @param x Borrowed output four fixture-unit x coordinates.
     * @param y Borrowed output four fixture-unit y coordinates.
     * @param z Borrowed output four zero elevations.
     * @param c Borrowed output one native cell (0,1,2,3).
     * @return True after geometry and cell assignment; exceptions can partially update
     * outputs. Temporary display triangles are discarded; no references are retained.
     *
     */
    bool readCells(std::vector<double> &x, std::vector<double> &y, std::vector<double> &z,
                   std::vector<std::array<int, 4>> &c) override
    {
        std::vector<std::array<int, 3>> t;
        readMeshGeometry(x, y, z, t);
        c = {{0, 1, 2, 3}};
        return true;
    }
};
/** @brief Three frames of the panel fixture whose one valid cell reads time + 1, so each frame
 *  has its own range: stands in for the frames a live run appends. */
class PanelTimedVariableSource : public PanelVariableSource
{
public:
    int timeCount() const override { return 3; }
    QVector<openswmmvis::io::Mesh2DResultVariable>
    faceVariables(QStringList *warnings = nullptr) const override
    {
        auto vars = PanelVariableSource::faceVariables(warnings);
        for (auto &v : vars)
            v.frameCount = 3;
        return vars;
    }
    bool readFaceVariableAt(const openswmmvis::io::Mesh2DResultVariable &, int time,
                            std::vector<float> &out,
                            std::vector<openswmmvis::io::Mesh2DValueStatus> &status) override
    {
        out = {float(time + 1)};
        status = {openswmmvis::io::Mesh2DValueStatus::Valid};
        return true;
    }
};
class TestClassificationBinding : public IClassificationBinding
{
public:
    OpenSWMM::Render::ClassificationScheme value;
    QPair<double, double> range{0.0, 10.0};
    QVector<double> samples;
    int writes = 0;
    /**
     *
     * @brief Read the fake binding scheme.
     * @return By-value scheme copy; mutations require setScheme to affect the binding.
     *
     */
    OpenSWMM::Render::ClassificationScheme scheme() const override { return value; }
    /**
     *
     * @brief Replace the fake binding scheme and count every write.
     * @param s Borrowed source copied into value without validation/equality suppression.
     * Increments writes after copy; performs no model mutation or signal emission.
     *
     */
    void setScheme(const OpenSWMM::Render::ClassificationScheme &s) override
    {
        value = s;
        ++writes;
    }
    /**
     *
     * @brief Read the configured fake data bounds.
     * @return By-value pair, initially [0,10], in the fixture scalar units.
     *
     */
    QPair<double, double> dataRange() const override { return range; }
    /**
     *
     * @brief Read configured fake classification samples.
     * @return Owned implicitly shared vector; initially empty, no dataset sampling.
     *
     */
    QVector<double> sampleValues() const override { return samples; }
    /**
     *
     * @brief Advertise custom bounds for all binding test cases.
     * @return Always true, without checking sample/range validity.
     *
     */
    bool supportsCustomRange() const override { return true; }
};
/**
 *
 * @brief Select the directory for style-control screenshots and isolated settings.
 * @return SWMMVIS_STYLE_TEST_OUTPUT verbatim when set, otherwise the relative
 * test_stylecontrols_output path. Does not create or validate the directory.
 *
 */
QString outputDir()
{
    return qEnvironmentVariable("SWMMVIS_STYLE_TEST_OUTPUT",
                                QStringLiteral("test_stylecontrols_output"));
}

/** @brief Show the result display tab whose page has object name @p name. */
void showDisplayTab(QWidget &panel, const char *name)
{
    auto *tabs = panel.findChild<QTabWidget *>("resultDisplayTabs");
    QVERIFY(tabs);
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->widget(i)->objectName() == QLatin1String(name))
            tabs->setCurrentIndex(i);
    QCOMPARE(tabs->currentWidget()->objectName(), QString::fromLatin1(name));
}

/** @return The range box of @p editor with accessible name @p name, or null. */
QDoubleSpinBox *rangeSpin(QWidget *editor, const char *name)
{
    for (auto *spin : editor->findChildren<QDoubleSpinBox *>())
        if (spin->accessibleName() == QLatin1String(name))
            return spin;
    return nullptr;
}

class ObservedSunThumb : public SunPositionThumb
{
public:
    int paints = 0;

protected:
    /**
     *
     * @brief Count each sun-thumb paint before delegating to the production widget.
     * @param event Borrowed Qt paint event, valid for the synchronous GUI-thread call.
     * Increments paints even if base painting fails; does not retain/delete the event.
     *
     */
    void paintEvent(QPaintEvent *event) override
    {
        ++paints;
        SunPositionThumb::paintEvent(event);
    }
};
}

class TestStyleControls : public QObject
{
    Q_OBJECT
private slots:
    /**
     *
     * @brief Require scalar contour/label presentation controls and known-unit GIS export gating.
     * Checks accessible presentation naming, then switches to unknown-unit groundwater
     * metadata and requires GIS export disabled after deferred editor deletion.
     *
     */
    void additionalScalarPresentationAndGisUnitGate()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>());
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id())); // the added row
        // Independent display toggles (unified rendering, 2026-11-01).
        auto *cellFill = panel.findChild<QCheckBox *>("additionalResultCellFill");
        auto *filled = panel.findChild<QCheckBox *>("additionalResultFilledContours");
        auto *isolines = panel.findChild<QCheckBox *>("additionalResultIsolines");
        auto *labels = panel.findChild<QCheckBox *>("additionalResultCellLabels");
        QVERIFY(cellFill && filled && isolines && labels);
        cellFill->setChecked(false);
        isolines->setChecked(true);
        QCOMPARE(sub->fillStyle()->presentation(),
                 OpenSWMM::Render::ResultScalarStyle::Presentation::Contours);
        auto *accessible = QAccessible::queryAccessibleInterface(isolines);
        QVERIFY(accessible);
        QVERIFY(!accessible->text(QAccessible::Name).isEmpty());
        isolines->setChecked(false);
        labels->setChecked(true);
        QCOMPARE(sub->fillStyle()->presentation(),
                 OpenSWMM::Render::ResultScalarStyle::Presentation::Labels);
        // Cell fill, filled contours and labeled isolines together.
        cellFill->setChecked(true);
        filled->setChecked(true);
        isolines->setChecked(true);
        QVERIFY(sub->fillStyle()->cellFill() && sub->fillStyle()->filledContours() &&
                sub->fillStyle()->isolines() && sub->fillStyle()->cellLabels());
        QVERIFY(panel.findChild<QPushButton *>("additionalResultGisExport")->isEnabled());
        sub->setVariableKey(layer.resultVariables()[1].key());
        panel.focusResult(sub->id());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!panel.findChild<QPushButton *>("additionalResultGisExport")->isEnabled());
    }
    /**
     *
     * @brief Require two added scalar results to have independent opacity/missing-color edits and
     * permit selected removal.
     *
     */
    void additionalResultsIndependentAndRemovable()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>());
        Swmm2DResultsStylePanel panel(&layer);
        auto *tree = panel.findChild<QTreeView *>("additionalResultList");
        QVERIFY(tree);
        auto *model = tree->model();
        // Both fields are listed unchecked (neither is a default): checking one adds its row.
        const auto offer = [&](const QString &key) {
            const auto hits = model->match(model->index(0, 0), Qt::UserRole,
                                           QStringLiteral("offer:") + key, 1,
                                           Qt::MatchExactly | Qt::MatchRecursive);
            return hits.isEmpty() ? QModelIndex() : hits.first();
        };
        const auto vars = layer.resultVariables();
        QCOMPARE(vars.size(), 2);
        QVERIFY(offer(vars[0].key()).isValid() && offer(vars[1].key()).isValid());
        const auto rowIds = [&layer] {
            QStringList ids;
            for (auto *s : layer.sublayers())
                if (qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(s))
                    ids << s->id();
            return ids;
        };
        QVERIFY(rowIds().isEmpty());
        model->setData(offer(vars[0].key()), Qt::Checked, Qt::CheckStateRole);
        QTRY_COMPARE(rowIds().size(), 1);
        // Look at another display of the first new row: the next new row still opens on Fill.
        auto *shownTabs = panel.findChild<QTabWidget *>("resultDisplayTabs");
        QVERIFY(shownTabs);
        for (int i = 0; i < shownTabs->count(); ++i)
            if (shownTabs->widget(i)->objectName() == QLatin1String("resultLabelsTab"))
                shownTabs->setCurrentIndex(i);
        model->setData(offer(vars[1].key()), Qt::Checked, Qt::CheckStateRole);
        QTRY_COMPARE(rowIds().size(), 2);
        auto *a = qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(
            OpenSWMM::Render::ISublayerHost::findSublayer(layer, rowIds()[0]));
        auto *b = qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(
            OpenSWMM::Render::ISublayerHost::findSublayer(layer, rowIds()[1]));
        QVERIFY(a && b && a != b);
        if (a->variableKey() != vars[0].key())
            std::swap(a, b);
        QCOMPARE(a->variableKey(), vars[0].key());
        QCOMPARE(b->variableKey(), vars[1].key());
        QVERIFY(a->isVisible() && b->isVisible()); // both drawn: one does not replace the other
        // Checking selects the new row, on its first tab.
        QTRY_COMPARE(tree->currentIndex().data(Qt::UserRole).toString(), b->id());
        auto *tabs = panel.findChild<QTabWidget *>("resultDisplayTabs");
        QVERIFY(tabs);
        QCOMPARE(tabs->currentWidget()->objectName(), QStringLiteral("resultFillTab"));
        auto *opacity = panel.findChild<QDoubleSpinBox *>("additionalResultOpacity");
        QVERIFY(opacity);
        opacity->setValue(35);
        QCOMPARE(b->opacity(), .35);
        QCOMPARE(a->opacity(), 1.);
        auto *missing = panel.findChild<ColorButton *>("additionalResultMissing");
        QVERIFY(missing);
        missing->setColor(Qt::red);
        QCOMPARE(b->fillStyle()->missingColor(), QColor(Qt::red));
        QVERIFY(a->fillStyle()->missingColor() != QColor(Qt::red));
        // Remove selects the neighboring row: remove a row between two others, whose
        // neighbor is not the first row (where the selection would fall back to). Saved projects
        // can hold two rows of one field.
        QVERIFY(layer.addResultSublayer(vars[0].key()));
        QVERIFY(layer.addResultSublayer(vars[0].key()));
        QTRY_COMPARE(rowIds().size(), 4);
        QVERIFY(panel.focusResult(a->id()));
        QModelIndex current = tree->currentIndex();
        const QModelIndex group = current.parent();
        QVERIFY(tree->model()->rowCount(group) >= 3);
        current = tree->model()->index(1, 0, group);
        const QString removed = current.data(Qt::UserRole).toString();
        QVERIFY(panel.focusResult(removed));
        const QString expected = current.siblingAtRow(2).data(Qt::UserRole).toString();
        QVERIFY(!expected.isEmpty());
        QVERIFY(expected != tree->model()->index(0, 0, group).data(Qt::UserRole).toString());
        panel.findChild<QPushButton *>("additionalResultRemove")->click();
        QVERIFY(!OpenSWMM::Render::ISublayerHost::findSublayer(layer, removed));
        QCOMPARE(rowIds().size(), 3);
        QCOMPARE(tree->currentIndex().data(Qt::UserRole).toString(), expected);
    }
    /**
     *
     * @brief Require a rejected classification-break draft and its editor instance to survive
     * cell selection changes without committing.
     *
     */
    void additionalResultsRetainDraftDuringSelectionChanges()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>());
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        auto scheme = sub->fillStyle()->scheme();
        scheme.setUseCustomRange(true);
        scheme.setMode(OpenSWMM::Render::ClassificationScheme::ClassMode::Classified);
        scheme.setRangeMin(0);
        scheme.setRangeMax(10);
        scheme.setMethod(OpenSWMM::Render::BinMethod::Manual);
        scheme.setManualBreaks({3, 7});
        sub->fillStyle()->setScheme(scheme);
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id()));
        auto *editor = panel.findChild<ClassificationEditor *>("additionalResultClassification");
        QVERIFY(editor);
        auto *table = editor->findChild<QTableView *>();
        QVERIFY(table);
        QVERIFY(table->model()->setData(table->model()->index(0, 1), QStringLiteral("oops")));
        QVERIFY(!editor->hasValidDraft());
        layer.highlightCells({0});
        QCOMPARE(panel.findChild<ClassificationEditor *>("additionalResultClassification"), editor);
        QCOMPARE(table->model()->index(0, 1).data().toString(), QStringLiteral("oops"));
        QVERIFY(!editor->hasValidDraft());
    }
    /** @brief Frames arriving while the user types a fixed (user) range on the Filled contours tab
     *  leave the typed text alone; it commits on Enter and the editor catches up once focus
     *  leaves it. */
    void liveFramesKeepTheCustomRangeBeingTyped()
    {
        using OpenSWMM::Render::ClassificationScheme;
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelTimedVariableSource>());
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        auto *style = sub->fillStyle();
        auto scheme = style->bandScheme();
        scheme.setMode(ClassificationScheme::ClassMode::Classified);
        scheme.setRangeMode(OpenSWMM::Render::RangeMode::FixedUser);
        scheme.setUseCustomRange(true);
        scheme.setRangeMin(0);
        scheme.setRangeMax(10);
        style->setBandScheme(scheme);
        style->setFilledContours(true);
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id()));
        showDisplayTab(panel, "resultFilledContoursTab");
        panel.show();
        QVERIFY(QTest::qWaitForWindowActive(&panel));
        auto *editor =
            panel.findChild<ClassificationEditor *>("additionalResultBandClassification");
        QVERIFY(editor && editor->isEnabled());
        auto *minSpin = rangeSpin(editor, "Minimum classification value");
        QVERIFY(minSpin && minSpin->isVisible());
        minSpin->setFocus();
        QTRY_VERIFY(minSpin->hasFocus());
        minSpin->selectAll();
        QTest::keyClicks(minSpin, QStringLiteral("2.5"));
        QCOMPARE(minSpin->cleanText(), QStringLiteral("2.5"));
        for (int t : {1, 2, 0}) {
            layer.setCurrentTimeIndex(t);
            QCoreApplication::processEvents();
            QCOMPARE(minSpin->cleanText(), QStringLiteral("2.5"));
        }
        QCOMPARE(style->bandScheme().rangeMin(), 0.0); // typed, not yet committed
        QTest::keyClick(minSpin, Qt::Key_Return);
        QCOMPARE(style->bandScheme().rangeMin(), 2.5);
        panel.findChild<QTreeView *>("additionalResultList")->setFocus();
        QTRY_VERIFY(!minSpin->hasFocus());
        layer.setCurrentTimeIndex(1);
        QTRY_COMPARE(minSpin->value(), 2.5);
        QVERIFY(editor->hasValidDraft());
    }
    /** @brief A fixed (user) range editor shows nothing new when only the frame changes: its
     *  class table is not rebuilt, so a selected class stays selected. */
    void liveFramesLeaveAFixedRangeEditorStill()
    {
        using OpenSWMM::Render::ClassificationScheme;
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelTimedVariableSource>());
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        auto scheme = sub->fillStyle()->scheme();
        scheme.setMode(ClassificationScheme::ClassMode::Classified);
        scheme.setRangeMode(OpenSWMM::Render::RangeMode::FixedUser);
        scheme.setUseCustomRange(true);
        scheme.setRangeMin(0);
        scheme.setRangeMax(10);
        sub->fillStyle()->setScheme(scheme);
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id()));
        auto *editor = panel.findChild<ClassificationEditor *>("additionalResultClassification");
        QVERIFY(editor);
        auto *table = editor->findChild<QTableView *>();
        QVERIFY(table && table->model()->rowCount() > 2);
        table->selectRow(1);
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
        for (int t : {1, 2}) {
            layer.setCurrentTimeIndex(t);
            QCoreApplication::processEvents();
        }
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
        QCOMPARE(table->selectionModel()->selectedRows().first().row(), 1);
    }
    /** @brief A per-frame range still follows each frame while nobody edits the editor. */
    void perFrameRangeFollowsEachFrame()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelTimedVariableSource>());
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        auto scheme = sub->fillStyle()->scheme();
        scheme.setRangeMode(OpenSWMM::Render::RangeMode::PerFrameAutoStretch);
        scheme.setUseCustomRange(false);
        sub->fillStyle()->setScheme(scheme);
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id()));
        auto *editor = panel.findChild<ClassificationEditor *>("additionalResultClassification");
        QVERIFY(editor);
        auto *minSpin = rangeSpin(editor, "Minimum classification value");
        QVERIFY(minSpin);
        for (int t : {1, 2, 0}) {
            layer.setCurrentTimeIndex(t);
            QCoreApplication::processEvents();
            QCOMPARE(minSpin->value(), double(t + 1));
        }
    }
    /** @brief A result row's fill editor shows log scale and the out-of-range colors, and
     *  they write the row's scheme. */
    void additionalResultsOfferOutsideRangeControls()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>());
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id()));
        auto *editor = panel.findChild<ClassificationEditor *>("additionalResultClassification");
        QVERIFY(editor);
        auto *log = editor->findChild<QCheckBox *>("classificationLogScale");
        QVERIFY(log && log->isVisibleTo(editor));
        QVERIFY(editor->findChild<QCheckBox *>("classificationBelowCheck")->isVisibleTo(editor));
        QVERIFY(!sub->fillStyle()->scheme().logScale());
        log->click();
        QVERIFY(sub->fillStyle()->scheme().logScale());
    }
    /**
     *
     * @brief Require an unavailable variable key to remain selected while classification and
     * export are disabled.
     *
     */
    void additionalResultsRetainUnavailableVariable()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>());
        const QString key = "groundwater:missing:species:Unavailable";
        auto *sub = layer.addResultSublayer(key);
        QVERIFY(sub);
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id())); // the added row
        auto *field = panel.findChild<QLabel *>("additionalResultField");
        QVERIFY(field);
        QVERIFY(field->text().contains(key));
        QCOMPARE(sub->variableKey(), key);
        auto *editor = panel.findChild<ClassificationEditor *>("additionalResultClassification");
        QVERIFY(editor);
        QVERIFY(!editor->isEnabled());
        // The contour-line editor has no range either: it must not block OK/Apply.
        auto *contour =
            panel.findChild<ClassificationEditor *>("additionalResultContourClassification");
        QVERIFY(contour);
        QVERIFY(!contour->isEnabled() && contour->hasValidDraft());
        auto *exportButton = panel.findChild<QPushButton *>("additionalResultExport");
        QVERIFY(exportButton);
        QVERIFY(!exportButton->isEnabled());
    }
    /**
     *
     * @brief Require either display triangle of a selected native quad to produce one native-cell
     * inspection row with Valid status.
     *
     */
    void additionalResultsInspectionMapsQuadTrianglesToCell()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelQuadVariableSource>());
        QVERIFY(layer.triCellMap().size() >= 2);
        layer.highlightCells({0, 1});
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id())); // the added row
        auto *table = panel.findChild<QTableWidget *>("additionalResultInspection");
        QVERIFY(table);
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 0)->text(), QStringLiteral("1 (first of 1 selected)"));
        layer.highlightCells({1});
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 1)->text(), QStringLiteral("Valid"));
    }
    /**
     *
     * @brief Require scalar inspection to distinguish valid zero from waterless/unknown-unit data
     * and gate export.
     * Shows the results panel and writes additional_results_panel.png in outputDir();
     * requires GUI capture and writable output. Deferred widget deletion is processed.
     *
     */
    void additionalResultsInspectionAndUnitGate()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>());
        layer.highlightCells({0});
        auto vars = layer.resultVariables();
        auto *sub = layer.addResultSublayer(vars[0].key());
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id())); // the added row
        auto *table = panel.findChild<QTableWidget *>("additionalResultInspection");
        QVERIFY(table);
        QCOMPARE(table->item(0, 1)->text(), QStringLiteral("Valid"));
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("0"));
        QVERIFY(panel.findChild<QPushButton *>("additionalResultExport")->isEnabled());
        // The hand-added row (rows no longer paint last: the mesh wireframe is above them).
        QVERIFY(panel.focusResult(sub->id()));
        panel.resize(940, 860);
        panel.show();
        QTest::qWait(30);
        QVERIFY(QDir().mkpath(outputDir()));
        QVERIFY(panel.grab().save(QDir(outputDir()).filePath("additional_results_panel.png")));
        sub->setVariableKey(vars[1].key()); // re-keyed by code (the panel never re-keys a row)
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        table = panel.findChild<QTableWidget *>("additionalResultInspection");
        QVERIFY(table);
        QCOMPARE(table->item(0, 1)->text(), QStringLiteral("Waterless"));
        QVERIFY(!panel.findChild<QPushButton *>("additionalResultExport")->isEnabled());
    }
    /**
     *
     * @brief Require deleting the associated layer to disable its panel and remove classification
     * editors after deferred cleanup.
     *
     */
    void resultsPanelInvalidatesWithLayer()
    {
        auto layer = std::make_unique<SWMM2DResultsLayer>();
        QVERIFY(layer->addResultSublayer(QStringLiteral("surface:Mesh2_face_depth")));
        Swmm2DResultsStylePanel panel(layer.get());
        QVERIFY(panel.focusResult(QStringLiteral("results2d.cellDepthFill")));
        QVERIFY(!panel.findChildren<ClassificationEditor *>().isEmpty());
        auto *tree = panel.findChild<QTreeView *>("additionalResultList");
        auto *model = qobject_cast<QStandardItemModel *>(tree->model());
        QVERIFY(model);
        // No source, no catalog: no field is offered.
        QVERIFY(model->match(model->index(0, 0), Qt::UserRole, QStringLiteral("offer:"), 1,
                             Qt::MatchStartsWith | Qt::MatchRecursive)
                    .isEmpty());
        layer.reset();
        QVERIFY(!panel.isEnabled());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(panel.findChildren<ClassificationEditor *>().isEmpty());
        // The tree no longer writes to the deleted layer.
        const auto row = model->match(model->index(0, 0), Qt::CheckStateRole, Qt::Checked, 1,
                                      Qt::MatchExactly | Qt::MatchRecursive);
        QVERIFY(!row.isEmpty());
        model->setData(row.first(), Qt::Unchecked, Qt::CheckStateRole);
    }
    /**
     *
     * @brief Require any discovered elevation combo row to be disabled.
     * The case permits no such row and does not assert that an elevation choice exists.
     *
     */
    void legacyElevationIsNotAnEnabledDeadControl()
    {
        SWMM2DResultsLayer layer;
        QVERIFY(layer.addResultSublayer(QStringLiteral("surface:Mesh2_face_depth")));
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(QStringLiteral("results2d.cellDepthFill")));
        for (auto *combo : panel.findChildren<QComboBox *>()) {
            const int row = combo->findData(QStringLiteral("elevation"));
            if (row >= 0)
                QVERIFY(
                    !(combo->model()->flags(combo->model()->index(row, 0)) & Qt::ItemIsEnabled));
        }
    }
    /** @brief A display tab carries a check while its display is on, whether the toggle is set
     * on the tab or elsewhere; the Data tab never does. */
    void displayTabCaptionShowsActiveDisplays()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>());
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id()));
        auto *tabs = panel.findChild<QTabWidget *>("resultDisplayTabs");
        QVERIFY(tabs);
        const auto icon = [tabs](const char *page) {
            for (int i = 0; i < tabs->count(); ++i)
                if (tabs->widget(i)->objectName() == QLatin1String(page))
                    return !tabs->tabIcon(i).isNull();
            return false;
        };
        QStringList pages;
        for (int i = 0; i < tabs->count(); ++i)
            pages << tabs->widget(i)->objectName();
        QCOMPARE(pages, (QStringList{"resultFillTab", "resultFilledContoursTab",
                                     "resultContourLinesTab", "resultLabelsTab", "resultDataTab"}));
        QVERIFY(icon("resultFillTab") && !icon("resultContourLinesTab")); // fill on by default
        sub->fillStyle()->setIsolines(true); // set elsewhere: the tab follows
        QVERIFY(icon("resultContourLinesTab"));
        QVERIFY(panel.findChild<QCheckBox *>("additionalResultIsolines")->isChecked());
        panel.findChild<QCheckBox *>("additionalResultCellFill")->setChecked(false);
        QVERIFY(!sub->fillStyle()->cellFill());
        QVERIFY(!icon("resultFillTab"));
        QVERIFY(!icon("resultDataTab"));
    }
    /** @brief The Fill and Contour lines editors each write their own scheme, whatever displays
     * are on (the old single editor followed the presentation). */
    void fillAndContourEditorsEditTheirOwnSchemes()
    {
        using OpenSWMM::Render::ClassificationScheme;
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>());
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        auto *style = sub->fillStyle();
        const auto manual = [](QVector<double> breaks) {
            ClassificationScheme scheme;
            scheme.setMode(ClassificationScheme::ClassMode::Classified);
            scheme.setUseCustomRange(true);
            scheme.setRangeMin(0);
            scheme.setRangeMax(10);
            scheme.setMethod(OpenSWMM::Render::BinMethod::Manual);
            scheme.setManualBreaks(breaks);
            return scheme;
        };
        style->setScheme(manual({3, 7}));
        style->contourStyle()->setScheme(manual({2, 8}));
        style->setCellFill(false); // contour lines only
        style->setIsolines(true);
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id()));
        const auto edit = [&panel](const char *name, const QString &text) {
            auto *editor = panel.findChild<ClassificationEditor *>(name);
            QVERIFY(editor);
            auto *table = editor->findChild<QTableView *>();
            QVERIFY(table && table->model()->rowCount() > 1);
            QVERIFY(table->model()->setData(table->model()->index(0, 1), text));
            QVERIFY(editor->hasValidDraft());
        };
        edit("additionalResultClassification", QStringLiteral("4"));
        QCOMPARE(style->scheme().manualBreaks(), (QVector<double>{4, 7}));
        QCOMPARE(style->contourStyle()->scheme().manualBreaks(), (QVector<double>{2, 8}));
        edit("additionalResultContourClassification", QStringLiteral("1"));
        QCOMPARE(style->contourStyle()->scheme().manualBreaks(), (QVector<double>{1, 8}));
        QCOMPARE(style->scheme().manualBreaks(), (QVector<double>{4, 7}));
    }
    /** @brief Filled contours take the fill classification's class count, edited from either tab;
     * the label settings of the Labels and Contour lines tabs are one model, and cell labels use
     * them even while contour labels are off. */
    void sharedSettingsFollowAcrossTabs()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>());
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        auto *style = sub->fillStyle();
        auto classified = style->scheme();
        classified.setMode(OpenSWMM::Render::ClassificationScheme::ClassMode::Classified);
        style->setScheme(classified);
        // A contour scheme saved continuous: its classes stay editable.
        auto continuous = style->contourStyle()->scheme();
        continuous.setMode(OpenSWMM::Render::ClassificationScheme::ClassMode::Continuous);
        style->contourStyle()->setScheme(continuous);
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id()));
        // Filled contours have their own classes and editor; the fill's classes do not move.
        auto *bands = panel.findChild<ClassificationEditor *>("additionalResultBandClassification");
        QVERIFY(bands);
        const int fillClasses = style->scheme().classCount();
        auto bandScheme = style->bandScheme();
        bandScheme.setClassCount(fillClasses == 5 ? 6 : 5);
        style->setBandScheme(bandScheme);
        bands->refresh();
        bool bandFollows = false;
        for (auto *spin : bands->findChildren<QSpinBox *>())
            bandFollows |= spin->maximum() == 64 && spin->value() == bandScheme.classCount();
        QVERIFY(bandFollows);
        QCOMPARE(style->scheme().classCount(), fillClasses);
        QList<QSpinBox *> decimals;
        for (auto *spin : panel.findChildren<QSpinBox *>())
            if (spin->accessibleName() == QStringLiteral("Label decimal places"))
                decimals << spin;
        QCOMPARE(decimals.size(), 2); // Contour lines and Labels
        decimals[0]->setValue(4);
        QCOMPARE(style->contourStyle()->labelDecimals(), 4);
        QCOMPARE(decimals[1]->value(), 4);
        style->contourStyle()->setLabels(false);
        QVERIFY(decimals[0]->isEnabled() && decimals[1]->isEnabled());
        // Contour lines keep their 1-256 level count on the classification editor.
        style->contourStyle()->setIsoValueCount(100);
        auto *contour =
            panel.findChild<ClassificationEditor *>("additionalResultContourClassification");
        QVERIFY(contour);
        contour->refresh();
        bool counted = false;
        for (auto *spin : contour->findChildren<QSpinBox *>())
            counted |= spin->maximum() == 256 && spin->value() == 100 && !spin->isHidden();
        QVERIFY(counted);
    }
    /** @brief The shown display stays in front across rows, and a new frame (live runs emit one
     * per tick) keeps the page instead of rebuilding it. */
    void displayTabSurvivesRowSwitchAndRefresh()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>());
        auto *a = layer.addResultSublayer(layer.resultVariables()[0].key());
        auto *b = layer.addResultSublayer(layer.resultVariables()[0].key());
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(a->id()));
        const auto tabs = [&panel] { return panel.findChild<QTabWidget *>("resultDisplayTabs"); };
        for (int i = 0; i < tabs()->count(); ++i)
            if (tabs()->widget(i)->objectName() == QLatin1String("resultLabelsTab"))
                tabs()->setCurrentIndex(i);
        QVERIFY(panel.focusResult(b->id()));
        QCOMPARE(tabs()->currentWidget()->objectName(), QStringLiteral("resultLabelsTab"));
        auto *page = tabs();
        auto *opacity = panel.findChild<QDoubleSpinBox *>("additionalResultOpacity");
        emit layer.timeRangeChanged(0, 0);
        QCOMPARE(tabs(), page);
        QCOMPARE(panel.findChild<QDoubleSpinBox *>("additionalResultOpacity"), opacity);
    }
    /** @brief Filled contours classify with their own editor: a classification the data
     * cannot take (logarithmic over zeros) is refused there, and never changes the fill. */
    void bandClassificationRefusesAnInvalidScheme()
    {
        using BM = OpenSWMM::Render::BinMethod;
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<PanelVariableSource>()); // every value 0
        auto *sub = layer.addResultSublayer(layer.resultVariables()[0].key());
        auto *style = sub->fillStyle();
        Swmm2DResultsStylePanel panel(&layer);
        QVERIFY(panel.focusResult(sub->id()));
        auto *bands = panel.findChild<ClassificationEditor *>("additionalResultBandClassification");
        QVERIFY(bands);
        const auto fillMethod = style->scheme().method();
        auto log = style->bandScheme();
        log.setMethod(BM::Logarithmic);
        QVERIFY(!log.validationError(0, 0).isEmpty()); // the reason the editor would show
        auto quantile = style->bandScheme();
        quantile.setMethod(BM::Quantile);
        style->setBandScheme(quantile);
        QCOMPARE(style->bandScheme().method(), BM::Quantile);
        QCOMPARE(style->scheme().method(), fillMethod);
        QVERIFY(!panel.findChild<QComboBox *>("additionalResultBandMethod"));
    }
    /**
     *
     * @brief Register text rows for nonnumeric, NaN, infinity, descending, duplicate and
     * outside-range manual breaks.
     *
     */
    void classificationBreakDraftValidation_data()
    {
        QTest::addColumn<QString>("text");
        QTest::newRow("not-a-number") << QStringLiteral("oops");
        QTest::newRow("nonfinite") << QStringLiteral("nan");
        QTest::newRow("infinity") << QStringLiteral("inf");
        QTest::newRow("descending") << QStringLiteral("9");
        QTest::newRow("duplicate") << QStringLiteral("7");
        QTest::newRow("outside-range") << QStringLiteral("-1");
    }
    /**
     *
     * @brief Require each invalid text draft to remain visible without binding writes, then
     * commit a corrected break of four.
     * Consumes the QString text column and checks a nonempty validation status.
     *
     */
    void classificationBreakDraftValidation()
    {
        QFETCH(QString, text);
        TestClassificationBinding binding;
        binding.value.setMethod(OpenSWMM::Render::BinMethod::Manual);
        binding.value.setManualBreaks({3.0, 7.0});
        ClassificationEditor editor(&binding);
        const auto original = binding.value.toJson();
        auto *table = editor.findChild<QTableView *>();
        QVERIFY(table);
        QVERIFY(table->model()->setData(table->model()->index(0, 1), text));
        QCOMPARE(binding.value.toJson(), original);
        QCOMPARE(binding.writes, 0);
        auto *status = editor.findChild<QLabel *>("classificationStatus");
        QVERIFY(status);
        QVERIFY(!status->text().isEmpty());
        // Keep the rejected draft available, then commit a corrected value.
        QCOMPARE(table->model()->index(0, 1).data().toString(), text);
        QVERIFY(table->model()->setData(table->model()->index(0, 1), QStringLiteral("4")));
        QCOMPARE(binding.value.manualBreaks(), QVector<double>({4.0, 7.0}));
    }
    /**
     *
     * @brief Require editing one manual break to preserve the other unedited high-precision
     * double.
     *
     */
    void classificationEditingOneBreakPreservesOtherExactValues()
    {
        TestClassificationBinding binding;
        binding.value.setMethod(OpenSWMM::Render::BinMethod::Manual);
        binding.value.setManualBreaks({1.234567890123, 7.987654321098});
        binding.value.setLabelPrecision(2);
        ClassificationEditor editor(&binding);
        auto *table = editor.findChild<QTableView *>();
        QVERIFY(table);
        QVERIFY(table->model()->setData(table->model()->index(0, 1), QStringLiteral("2.5")));
        QCOMPARE(binding.value.manualBreaks(), QVector<double>({2.5, 7.987654321098}));
    }
    /**
     *
     * @brief Require reversed custom bounds to stay uncommitted until the other endpoint makes
     * the draft valid.
     *
     */
    void classificationInvalidRangeRemainsDraft()
    {
        TestClassificationBinding binding;
        binding.value.setUseCustomRange(true);
        binding.value.setRangeMin(1.0);
        binding.value.setRangeMax(8.0);
        ClassificationEditor editor(&binding);
        const auto spins = editor.findChildren<QDoubleSpinBox *>();
        QCOMPARE(spins.size(), 2);
        spins[0]->setValue(9.0);
        QCOMPARE(binding.value.rangeMin(), 1.0);
        QCOMPARE(binding.value.rangeMax(), 8.0);
        QCOMPARE(binding.writes, 0);
        spins[1]->setValue(10.0);
        QCOMPARE(binding.value.rangeMin(), 9.0);
        QCOMPARE(binding.value.rangeMax(), 10.0);
    }
    /**
     *
     * @brief Require editing the maximum bound to preserve the untouched minimum double exactly.
     *
     */
    void classificationRangeEditPreservesUntouchedPrecision()
    {
        TestClassificationBinding binding;
        binding.value.setUseCustomRange(true);
        binding.value.setRangeMin(0.1234567890123);
        binding.value.setRangeMax(8.9876543210987);
        ClassificationEditor editor(&binding);
        const auto spins = editor.findChildren<QDoubleSpinBox *>();
        QCOMPARE(spins.size(), 2);
        spins[1]->setValue(9.5);
        QCOMPARE(binding.value.rangeMin(), 0.1234567890123);
        QCOMPARE(binding.value.rangeMax(), 9.5);
    }
    /**
     *
     * @brief Register QString name rows for mixed case, hyphenated, legacy and whitespace-trimmed
     * builtin ramp aliases.
     *
     */
    void classificationRampAliasesAreRecognized_data()
    {
        QTest::addColumn<QString>("name");
        QTest::newRow("internal-lowercase") << QStringLiteral("viridis");
        QTest::newRow("display-mixed-case") << QStringLiteral("vIrIdIs");
        QTest::newRow("internal-hyphenated") << QStringLiteral("water-depth");
        QTest::newRow("legacy-internal") << QStringLiteral("legacy-swmm-pollutant");
        QTest::newRow("trimmed") << QStringLiteral("  Viridis  ");
    }
    /**
     *
     * @brief Require accepted ramp aliases to show no status and an unknown name to show an
     * enabled theme-text unavailable status.
     * Consumes the QString name column; refresh reads binding state without a write.
     *
     */
    void classificationRampAliasesAreRecognized()
    {
        QFETCH(QString, name);
        TestClassificationBinding binding;
        binding.value.setRampName(name);
        ClassificationEditor editor(&binding);
        auto *status = editor.findChild<QLabel *>("classificationStatus");
        QVERIFY(status);
        QVERIFY2(status->text().isEmpty(), qPrintable(status->text()));
        binding.value.setRampName(QStringLiteral("missing-test-ramp"));
        editor.refresh();
        QVERIFY(status->text().contains(QStringLiteral("unavailable")));
        QVERIFY(status->isEnabled());
        QVERIFY(status->styleSheet().contains(QStringLiteral("palette(text)")));
    }
    /**
     *
     * @brief Require Quantile missing-sample status to clear after supplying finite samples and
     * refreshing.
     *
     */
    void classificationMissingSamplesStatusRefreshes()
    {
        TestClassificationBinding binding;
        binding.value.setMethod(OpenSWMM::Render::BinMethod::Quantile);
        ClassificationEditor editor(&binding);
        auto *status = editor.findChild<QLabel *>("classificationStatus");
        QVERIFY(status);
        QVERIFY(!status->text().isEmpty());
        binding.samples = {0.0, 0.1, 0.2, 0.3, 1.0, 5.0, 8.0, 10.0};
        editor.refresh();
        QVERIFY(status->text().isEmpty());
    }
    /**
     *
     * @brief Require light/dark/system theme changes to preserve scheme JSON and produce no
     * binding writes.
     * Shows a classification editor; leaves global ThemeManager in Light mode rather
     * than restoring the previous mode.
     *
     */
    void classificationThemePreservesScientificDefinition()
    {
        TestClassificationBinding binding;
        binding.value.setRampName("Viridis");
        binding.value.setColorOverride(0, QColor("#d24a18"));
        ClassificationEditor editor(&binding);
        editor.show();
        const auto before = binding.value.toJson();
        auto *theme = ThemeManager::instance();
        theme->setMode(ThemeManager::Mode::Light);
        QCoreApplication::processEvents();
        theme->setMode(ThemeManager::Mode::Dark);
        QCoreApplication::processEvents();
        QCOMPARE(binding.value.toJson(), before);
        QCOMPARE(binding.writes, 0);
        theme->setMode(ThemeManager::Mode::System);
        QCoreApplication::processEvents();
        QCOMPARE(binding.value.toJson(), before);
        theme->setMode(ThemeManager::Mode::Light);
    }
    /**
     *
     * @brief Create outputDir and configure process-wide isolated INI settings/non-native
     * dialogs.
     * Sets organization/application identity and the user settings path; these global
     * values and QApplication dialog attribute are not restored by the fixture.
     *
     */
    void initTestCase()
    {
        QVERIFY(QDir().mkpath(outputDir()));
        QCoreApplication::setOrganizationName(QStringLiteral("openswmm-test"));
        QCoreApplication::setApplicationName(QStringLiteral("stylecontrols"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, outputDir());
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    }

    /**
     *
     * @brief Require color-button accessible description to track RGB/alpha, transparency and
     * invalid color, with idempotent change signals.
     *
     */
    void colorDescription_tracksValue()
    {
        ColorButton button;
        auto *iface = QAccessible::queryAccessibleInterface(&button);
        QVERIFY(iface);
        QCOMPARE(iface->role(), QAccessible::Button);
        QVERIFY(iface->text(QAccessible::Description).contains("#000000"));
        QVERIFY(iface->text(QAccessible::Description).contains("255"));
        QSignalSpy changed(&button, &ColorButton::colorChanged);
        button.setColor(QColor(18, 52, 86, 128));
        QVERIFY(iface->text(QAccessible::Description).contains("#123456"));
        QVERIFY(iface->text(QAccessible::Description).contains("128"));
        QCOMPARE(changed.count(), 1);
        button.setColor(button.color());
        QCOMPARE(changed.count(), 1);
        button.setColor(QColor(18, 52, 86, 0));
        QVERIFY(iface->text(QAccessible::Description).contains("0%"));
        button.setColor(QColor());
        QVERIFY(iface->text(QAccessible::Description).contains("No color"));

        ColorButton initial(QColor(171, 205, 239, 64));
        auto *initialIface = QAccessible::queryAccessibleInterface(&initial);
        QVERIFY(initialIface->text(QAccessible::Description).contains("#abcdef"));
        QVERIFY(initialIface->text(QAccessible::Description).contains("64"));
    }

    /**
     *
     * @brief Require a form buddy to supply the color-button accessible name, press action and
     * tab focus.
     *
     */
    void colorButton_preservesBuddyNameAndAction()
    {
        QWidget host;
        QFormLayout form(&host);
        auto *button = new ColorButton(&host);
        form.addRow(tr("&Water color:"), button);
        auto *iface = QAccessible::queryAccessibleInterface(button);
        QVERIFY(iface);
        QVERIFY(iface->text(QAccessible::Name).contains("Water color"));
        QVERIFY(iface->actionInterface());
        QVERIFY(iface->actionInterface()->actionNames().contains(
            QAccessibleActionInterface::pressAction()));
        QVERIFY(button->focusPolicy() & Qt::TabFocus);
    }

    /**
     *
     * @brief Register bool accept rows for keyboard color-picker acceptance and cancellation.
     *
     */
    void keyboardPicker_data()
    {
        QTest::addColumn<bool>("accept");
        QTest::newRow("accept") << true;
        QTest::newRow("cancel") << false;
    }

    /**
     *
     * @brief Require Space to open the color dialog and preserve/copy color with zero/one change
     * signals for cancel/accept.
     * Consumes bool accept; a 10-ms timer dismisses the active QColorDialog. Requires
     * a GUI event loop and fixture setup selecting non-native dialogs; checks updated
     * accessible color description after dismissal.
     *
     */
    void keyboardPicker()
    {
        QFETCH(bool, accept);
        ColorButton button(QColor(30, 60, 90));
        button.show();
        button.setFocus();
        QSignalSpy changed(&button, &ColorButton::colorChanged);
        const QColor selected(15, 45, 75, 128);
        bool opened = false;
        QTimer dismiss;
        connect(&dismiss, &QTimer::timeout, &button, [&] {
            auto *picker = qobject_cast<QColorDialog *>(QApplication::activeModalWidget());
            if (!picker)
                return;
            opened = true;
            picker->setCurrentColor(selected);
            if (accept)
                picker->accept();
            else
                picker->reject();
        });
        dismiss.start(10);
        QTest::keyClick(&button, Qt::Key_Space);
        dismiss.stop();
        QVERIFY(opened);
        QCOMPARE(button.color(), accept ? selected : QColor(30, 60, 90));
        QCOMPARE(changed.count(), accept ? 1 : 0);
        auto *iface = QAccessible::queryAccessibleInterface(&button);
        QVERIFY(iface->text(QAccessible::Description).contains(button.color().name()));
    }

    /**
     *
     * @brief Require two ramp-stop color buttons to have distinct accessible names containing
     * their one-based row and color.
     *
     */
    void rampStops_haveDistinctNames()
    {
        RasterColorRamp ramp;
        ramp.stops = {{0.0, Qt::blue}, {1.0, Qt::red}};
        ColorRampEditorDialog dialog(ramp);
        auto *table = dialog.findChild<QTableWidget *>();
        QVERIFY(table);
        QCOMPARE(table->rowCount(), 2);
        QSet<QString> names;
        for (int i = 0; i < table->rowCount(); ++i) {
            auto *button = qobject_cast<ColorButton *>(table->cellWidget(i, 1));
            QVERIFY(button);
            auto *iface = QAccessible::queryAccessibleInterface(button);
            const QString name = iface->text(QAccessible::Name);
            QVERIFY2(name.contains(QString::number(i + 1)), qPrintable(name));
            QVERIFY(name.contains("color", Qt::CaseInsensitive));
            names.insert(name);
        }
        QCOMPARE(names.size(), 2);
    }

    /**
     *
     * @brief Require the custom-ramp editor to open after the combo's own activation code has
     * returned, and to survive the combo being deleted while it is open (its page rebuilt
     * underneath).
     *
     */
    void rampEditorSurvivesItsComboBeingDeleted()
    {
        auto *host = new QWidget;
        auto *combo = new ColorRampComboBox(host);
        const QPointer<QWidget> alive(host);
        QCOMPARE(combo->itemText(combo->count() - 1), QStringLiteral("Edit Custom Ramp…"));
        bool sawEditor = false;
        QTimer poll;
        connect(&poll, &QTimer::timeout, this, [&] {
            if (alive && qobject_cast<ColorRampEditorDialog *>(QApplication::activeModalWidget())) {
                sawEditor = true;
                delete host;
            }
        });
        poll.start(10);
        QTest::keyClick(combo, Qt::Key_End); // activates the last row: Edit Custom Ramp…
        QVERIFY2(!sawEditor && alive, "the editor opens from the event loop, not the key press");
        QTRY_VERIFY(!alive);
        QVERIFY(sawEditor);
        QVERIFY(!QApplication::activeModalWidget());
    }

    /**
     *
     * @brief Require the ramp editor's Delete question to survive the combo, and with it the
     * editor, being deleted while the question is open.
     *
     */
    void rampDeleteQuestionSurvivesItsComboBeingDeleted()
    {
        const QString name = QStringLiteral("stylecontrols delete question");
        auto *prefs = PreferencesManager::instance();
        prefs->saveCustomColorRamp(name, RasterColorRamp::viridis());
        auto *host = new QWidget;
        auto *combo = new ColorRampComboBox(host);
        const QPointer<QWidget> alive(host);
        bool deleting = false, asked = false;
        QTimer poll;
        connect(&poll, &QTimer::timeout, this, [&] {
            QWidget *modal = QApplication::activeModalWidget();
            if (auto *editor = qobject_cast<ColorRampEditorDialog *>(modal); editor && !deleting) {
                for (auto *saved : editor->findChildren<QComboBox *>())
                    if (const int at = saved->findText(name); at >= 0)
                        saved->setCurrentIndex(at);
                for (auto *button : editor->findChildren<QPushButton *>())
                    if (button->text() == QStringLiteral("&Delete")) {
                        deleting = true;
                        QTimer::singleShot(0, button, &QPushButton::click);
                    }
            } else if (alive && qobject_cast<QMessageBox *>(modal)) {
                asked = true;
                delete host;
            }
        });
        poll.start(10);
        QTest::keyClick(combo, Qt::Key_End); // Edit Custom Ramp…
        QTRY_VERIFY(!alive);
        QVERIFY(asked);
        QVERIFY(!QApplication::activeModalWidget());
        QVERIFY(prefs->customColorRamps().contains(name)); // the question was never answered
        prefs->removeCustomColorRamp(name);
    }

    /**
     *
     * @brief Require a double-clicked class color to open its picker after the view handled the
     * click, seeded with the cell's color and written back to that cell even when the rows
     * were rebuilt meanwhile; and the picker to survive its table and model being deleted while
     * it is open.
     *
     */
    void classColourPickerSurvivesItsTableBeingDeleted()
    {
        auto *host = new QWidget;
        auto *model = new QStandardItemModel(1, 1, host);
        model->setData(model->index(0, 0), QColor(Qt::blue), Qt::BackgroundRole);
        auto *view = new QTableView(host);
        view->setModel(model);
        view->setItemDelegate(new ColorCellDelegate(view));
        host->resize(240, 140);
        host->show();
        QVERIFY(QTest::qWaitForWindowExposed(host));
        const QPointer<QWidget> alive(host);
        bool deleteWhileOpen = false;
        int opened = 0;
        QColor seed;
        QTimer poll;
        connect(&poll, &QTimer::timeout, this, [&] {
            auto *picker = qobject_cast<QColorDialog *>(QApplication::activeModalWidget());
            if (!picker)
                return;
            ++opened;
            seed = picker->currentColor();
            if (deleteWhileOpen)
                delete host;
            picker->setCurrentColor(QColor(Qt::red));
            picker->accept();
        });
        poll.start(10);
        const QPoint cell = view->visualRect(model->index(0, 0)).center();
        const auto doubleClick = [&] {
            QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, cell);
            QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, cell);
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, cell);
        };
        doubleClick();
        QCOMPARE(opened, 0); // opens from the event loop, after the view handled the click
        // A refresh rebuilding the rows before the picker opens (a live frame).
        model->setRowCount(0);
        model->setRowCount(1);
        model->setData(model->index(0, 0), QColor(Qt::blue), Qt::BackgroundRole);
        QTRY_COMPARE(model->index(0, 0).data(Qt::BackgroundRole).value<QColor>(), QColor(Qt::red));
        QCOMPARE(opened, 1);
        QCOMPARE(seed, QColor(Qt::blue));
        deleteWhileOpen = true;
        doubleClick();
        QCOMPARE(opened, 1);
        QTRY_VERIFY(!alive);
        QTRY_VERIFY(!QApplication::activeModalWidget());
        QCOMPARE(opened, 2);
    }

    /*! A-05: a color swatch is announced as its color. The text is written with the color
     *  when a classification table is built and when the class color picker changes it, and it
     *  is what the table's accessible cell reports to a screen reader. */
    void colourCellsExposeTheColourAsAccessibleText()
    {
        QCOMPARE(colorCellAccessibleText(QColor(0x1f, 0x77, 0xb4)),
                 QStringLiteral("Color #1f77b4"));
        QCOMPARE(colorCellAccessibleText(QColor(255, 0, 0, 128)),
                 QStringLiteral("Color #ff0000, 50% opaque"));
        QVERIFY(colorCellAccessibleText(QColor()).isEmpty());

        TestClassificationBinding binding;
        binding.value.setMethod(OpenSWMM::Render::BinMethod::Manual);
        binding.value.setManualBreaks({3.0, 7.0});
        ClassificationEditor editor(&binding);
        auto *table = editor.findChild<QTableView *>();
        QVERIFY(table);
        QAbstractItemModel *model = table->model();
        QVERIFY(model->rowCount() > 0);
        for (int r = 0; r < model->rowCount(); ++r) {
            const QModelIndex cell = model->index(r, 2);
            const QColor c = cell.data(Qt::BackgroundRole).value<QColor>();
            QVERIFY(c.isValid());
            QCOMPARE(cell.data(Qt::AccessibleTextRole).toString(), colorCellAccessibleText(c));
        }
        QAccessibleInterface *view = QAccessible::queryAccessibleInterface(table);
        QVERIFY(view && view->tableInterface());
        QAccessibleInterface *first = view->tableInterface()->cellAt(0, 2);
        QVERIFY(first);
        QCOMPARE(first->text(QAccessible::Name),
                 model->index(0, 2).data(Qt::AccessibleTextRole).toString());

        // The shared class color picker writes the text with the color it picks.
        QWidget host;
        auto *swatches = new QStandardItemModel(1, 1, &host);
        setColorCell(swatches, swatches->index(0, 0), QColor(Qt::blue));
        QCOMPARE(swatches->index(0, 0).data(Qt::AccessibleTextRole).toString(),
                 QStringLiteral("Color #0000ff"));
        auto *swatchView = new QTableView(&host);
        swatchView->setModel(swatches);
        swatchView->setItemDelegate(new ColorCellDelegate(swatchView));
        host.resize(240, 140);
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        QTimer poll;
        connect(&poll, &QTimer::timeout, this, [] {
            if (auto *picker = qobject_cast<QColorDialog *>(QApplication::activeModalWidget())) {
                picker->setCurrentColor(QColor(Qt::red));
                picker->accept();
            }
        });
        poll.start(10);
        const QPoint centre = swatchView->visualRect(swatches->index(0, 0)).center();
        // The view hands a double click to the delegate only after a press on the same cell.
        QTest::mouseClick(swatchView->viewport(), Qt::LeftButton, {}, centre);
        QTest::mouseDClick(swatchView->viewport(), Qt::LeftButton, {}, centre);
        QTest::mouseRelease(swatchView->viewport(), Qt::LeftButton, {}, centre);
        QTRY_COMPARE(swatches->index(0, 0).data(Qt::AccessibleTextRole).toString(),
                     QStringLiteral("Color #ff0000"));
    }

    /**
     *
     * @brief Require three distinct nonempty label-color accessible names including halo and
     * background.
     *
     */
    void labelColors_haveNames()
    {
        LabelConfigEditor editor;
        const auto buttons = editor.findChildren<ColorButton *>();
        QCOMPARE(buttons.size(), 3);
        QSet<QString> names;
        for (auto *button : buttons) {
            auto *iface = QAccessible::queryAccessibleInterface(button);
            const QString name = iface->text(QAccessible::Name);
            QVERIFY2(!name.isEmpty(), "Every label color control needs a name");
            names.insert(name);
        }
        QCOMPARE(names.size(), 3);
        QVERIFY(names.contains(QStringLiteral("Halo color")));
        QVERIFY(names.contains(QStringLiteral("Background color")));
    }

    /**
     *
     * @brief Require all discovered mesh-style color buttons to be named, with more than one
     * boundary-color control.
     *
     */
    void meshBoundaryColors_haveNames()
    {
        SWMM2DMeshLayer layer(mesh::MeshResult{});
        Swmm2DMeshStylePanel panel(&layer);
        // Pages build on selection: open the Boundary Conditions page.
        QVERIFY(panel.focusSublayer(QStringLiteral("mesh.bc")));
        const auto buttons = panel.findChildren<ColorButton *>();
        QVERIFY(!buttons.isEmpty());
        int boundaryNames = 0;
        for (auto *button : buttons) {
            auto *iface = QAccessible::queryAccessibleInterface(button);
            const QString name = iface->text(QAccessible::Name);
            QVERIFY2(!name.isEmpty(), "Every mesh style color control needs a name");
            if (name.contains("boundary color"))
                ++boundaryNames;
        }
        QVERIFY(boundaryNames > 1);
    }

    /**
     *
     * @brief Require a shown sun dial to repaint with theme changes and use palette Base at a
     * sampled interior pixel.
     * Writes sun_light.png, sun_dark.png and sun_light_again.png under outputDir();
     * requires GUI capture and writable output. Leaves the global theme in Light mode.
     *
     */
    void sunDial_tracksLiveTheme()
    {
        auto *theme = ThemeManager::instance();
        theme->setMode(ThemeManager::Mode::Light);
        ObservedSunThumb thumb;
        thumb.resize(110, 110);
        thumb.show();
        QTRY_VERIFY(thumb.paints > 0);
        auto verifyImage = [&](const QString &name) {
            const QImage image = thumb.grab().toImage();
            QVERIFY(image.save(outputDir() + "/" + name + ".png"));
            const qreal dpr = image.devicePixelRatio();
            // A point inside the dial, away from the sun, arrow and text.
            QCOMPARE(image.pixelColor(qRound(75 * dpr), qRound(55 * dpr)),
                     thumb.palette().color(QPalette::Base));
        };
        verifyImage("sun_light");
        const int beforeDark = thumb.paints;
        theme->setMode(ThemeManager::Mode::Dark);
        QTRY_VERIFY(thumb.paints > beforeDark);
        verifyImage("sun_dark");
        const int beforeLight = thumb.paints;
        theme->setMode(ThemeManager::Mode::Light);
        QTRY_VERIFY(thumb.paints > beforeLight);
        verifyImage("sun_light_again");
    }
};

QTEST_MAIN(TestStyleControls)
#include "test_stylecontrols.moc"
