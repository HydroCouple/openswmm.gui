/**
 * @file      test_layerstyledialog_transactions.cpp
 * @brief     Tests for layerstyledialog transactions.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/dialogs/layerstyledialog.h"
#include "layers/swmm2dresultslayer.h"
#include "layers/openswmmvislayer.h"
#include "layers/featurelayer.h"
#include "map/graphicsitems.h"
#include "map/mapextent.h"
#include "ui/dialogs/editors/gisvectorsymboleditor.h"
#include "ui/dialogs/labelstab.h"
#include "ui/widgets/colorbutton.h"
#include <QLineEdit>
#include "layers/swmm2dmeshlayer.h"
#include "mesh/meshresult.h"
#include "render/sublayers/meshfillsublayer.h"
#include "render/sublayers/resultscalarsublayer.h"
#include "ui/dialogs/ilayerstylesubject.h"
#include "ui/dialogs/swmm2dresultsstylepanel.h"
#include "ui/widgets/classificationeditor.h"
#include <QTableView>
#include "render/sublayers/contourbandsublayer.h"
#include <QDialogButtonBox>
#include <QPushButton>
#include <QUndoStack>
#include <QJsonDocument>
#include <QGraphicsScene>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

using openswmmvis::ui::LayerStyleDialog;

/** @brief Two wet triangles on a unit square, one frame: cell depths 0.5 m and 1.5 m.
 * A 2D results editor is enabled only while its row previews a finite range, so the
 * classification-draft cases need a layer with data. */
class TwoCellDepthSource : public IMesh2DSource
{
public:
    int vertexCount() const override { return 4; }
    int triangleCount() const override { return 2; }
    int timeCount() const override { return 1; }
    bool readMeshGeometry(std::vector<double> &vx, std::vector<double> &vy, std::vector<double> &vz,
                          std::vector<std::array<int, 3>> &tris) override
    {
        vx = {0.0, 1.0, 1.0, 0.0};
        vy = {0.0, 0.0, 1.0, 1.0};
        vz = {0.0, 0.0, 0.0, 0.0};
        tris = {{0, 1, 2}, {0, 2, 3}};
        return true;
    }
    bool readDepthsAt(int t, std::vector<float> &depths) override
    {
        if (t != 0)
            return false;
        depths = {0.5f, 1.5f};
        return true;
    }
    QVector<openswmmvis::io::Mesh2DResultVariable>
    faceVariables(QStringList *warnings = nullptr) const override
    {
        if (warnings)
            warnings->clear();
        openswmmvis::io::Mesh2DResultVariable depth;
        depth.dataset = QStringLiteral("Mesh2_face_depth");
        depth.domain = openswmmvis::io::Mesh2DResultVariable::Domain::Surface;
        depth.label = QStringLiteral("Depth");
        depth.units = QStringLiteral("m");
        depth.unitsKnown = true;
        depth.frameCount = 1;
        return {depth};
    }
    bool readFaceVariableAt(const openswmmvis::io::Mesh2DResultVariable &variable, int t,
                            std::vector<float> &values,
                            std::vector<openswmmvis::io::Mesh2DValueStatus> &status) override
    {
        if (variable.dataset != QStringLiteral("Mesh2_face_depth") || !readDepthsAt(t, values))
            return false;
        status.assign(values.size(), openswmmvis::io::Mesh2DValueStatus::Valid);
        return true;
    }
};

class GeneralStyleTestLayer : public OpenSWMMVisLayer
{
public:
    using OpenSWMMVisLayer::OpenSWMMVisLayer;
    /**
     *
     * @brief Provide a deliberate no-op scene hook for general-property dialog tests.
     * @param scene Borrowed scene, unused and not retained.
     * @param extent Borrowed map bounds, unused.
     * @param canvasSrs Borrowed optional destination CRS, unused and not retained.
     * Creates no items, caches or file output and does not mutate the fixture layer.
     *
     */
    void populateScene(QGraphicsScene *scene, const MapExtent &extent,
                       const SpatialReferenceSystem *canvasSrs) override
    {
    }
};

class NumberStyleTestObject : public QObject
{
    Q_OBJECT
    Q_PROPERTY(double amount MEMBER amount)
public:
    double amount = 0.0;
};

class ReorderedStyleTestLayer : public GeneralStyleTestLayer
{
public:
    NumberStyleTestObject first, second;
    bool reverse = false;
    /**
     *
     * @brief Build fresh property subjects in normal/reversed fixture order.
     * @return Owned wrappers borrowing member objects first/second, keyed by stable
     * IDs first/second. reverse changes enumeration order only; objects remain members
     * of this layer and must outlive wrappers. No values, files or undo history are edited.
     *
     */
    std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>> styleSubjects() override
    {
        std::vector<std::unique_ptr<openswmmvis::ui::ILayerStyleSubject>> result;
        auto add = [&](NumberStyleTestObject *object, const QString &id) {
            result.push_back(std::make_unique<openswmmvis::ui::LayerStyleSubject>(id, object, id));
        };
        auto *self = this;
        if (reverse) {
            add(&self->second, "second");
            add(&self->first, "first");
        } else {
            add(&self->first, "first");
            add(&self->second, "second");
        }
        return result;
    }
};

class TestLayerStyleDialogTransactions : public QObject
{
    Q_OBJECT
private slots:
    void featureLayerStylesAreIndependent_data()
    {
        using openswmmvis::feature::GeometryType;
        QTest::addColumn<int>("geometryType");
        QTest::addColumn<int>("symbolTab");
        QTest::newRow("points") << int(GeometryType::Point) << 0;
        QTest::newRow("lines") << int(GeometryType::LineString) << 1;
        QTest::newRow("polygons") << int(GeometryType::Polygon) << 2;
    }

    // Exercise real layer editors, scene items and project persistence for two
    // same-type/same-role tables in one GeoPackage, including Apply/Cancel/undo.
    void featureLayerStylesAreIndependent()
    {
        using namespace openswmmvis::feature;
        using namespace openswmmvis::ui;
        QFETCH(int, geometryType);
        QFETCH(int, symbolTab);
        const auto type = static_cast<GeometryType>(geometryType);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString gpkg = dir.filePath("features.gpkg");
        QString error;
        auto first = std::unique_ptr<FeatureLayer>(FeatureLayer::create(
            gpkg, "First", type, {}, {}, {}, FeatureLayerRole::General, &error));
        QVERIFY2(first, qPrintable(error));
        auto second = std::unique_ptr<FeatureLayer>(FeatureLayer::create(
            gpkg, "Second", type, {}, {}, {}, FeatureLayerRole::General, &error));
        QVERIFY2(second, qPrintable(error));
        Feature feature;
        feature.geometry.setType(type);
        Part part;
        part.exterior.pts = {{0, 0}};
        if (type != GeometryType::Point)
            part.exterior.pts.append({10, 0});
        if (type == GeometryType::Polygon)
            part.exterior.pts.append({0, 10});
        feature.geometry.parts().append(part);
        QVERIFY(first->addFeature(feature, &error) >= 0);
        QVERIFY(second->addFeature(feature, &error) >= 0);
        const auto originalFirst = first->symbol().toJson();
        const auto originalSecond = second->symbol().toJson();
        const QColor firstColor("#d34a7f"), secondColor("#1c527e");
        QUndoStack undo;
        LayerStyleDialog firstDialog(first.get(), "symbology", nullptr, &undo);
        LayerStyleDialog secondDialog(second.get(), "symbology");
        QVERIFY(firstDialog.findChild<LabelsTab *>());
        auto *firstEditor = firstDialog.findChild<GisVectorSymbolEditor *>();
        auto *secondEditor = secondDialog.findChild<GisVectorSymbolEditor *>();
        QVERIFY(firstEditor);
        QVERIFY(secondEditor);
        auto *firstTabs = firstEditor->findChild<QTabWidget *>();
        auto *secondTabs = secondEditor->findChild<QTabWidget *>();
        QVERIFY(firstTabs);
        QVERIFY(secondTabs);
        auto *firstControl = firstTabs->widget(symbolTab)->findChild<ColorButton *>();
        auto *secondControl = secondTabs->widget(symbolTab)->findChild<ColorButton *>();
        QVERIFY(firstControl);
        QVERIFY(secondControl);
        firstControl->setColor(firstColor);
        QCOMPARE(second->symbol().toJson(), originalSecond);
        firstDialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        firstControl->setColor(Qt::green);
        firstDialog.reject();
        const auto acceptedFirst = first->symbol().toJson();
        QCOMPARE(undo.count(), 1);
        undo.undo();
        QCOMPARE(first->symbol().toJson(), originalFirst);
        QCOMPARE(second->symbol().toJson(), originalSecond);
        undo.redo();
        QCOMPARE(first->symbol().toJson(), acceptedFirst);
        secondControl->setColor(secondColor);
        secondDialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        QCOMPARE(first->symbol().toJson(), acceptedFirst);

        auto checkScene = [type](GISVectorLayer *layer, const QColor &color) {
            QGraphicsScene scene;
            layer->populateScene(&scene, MapExtent(-1, -1, 11, 11), nullptr);
            QList<QGraphicsItem *> features;
            for (auto *item : scene.items())
                if (dynamic_cast<VectorPointItem *>(item) ||
                    dynamic_cast<VectorLineItem *>(item) ||
                    dynamic_cast<VectorPolygonPathItem *>(item))
                    features.append(item);
            // Labels are separate native scene items; this case verifies the
            // independently styled feature geometry rather than annotation count.
            QCOMPARE(features.size(), 1);
            auto *item = features.first();
            if (type == GeometryType::Point) {
                auto *point = dynamic_cast<VectorPointItem *>(item);
                QVERIFY(point);
                QCOMPARE(point->brush().color(), color);
            } else if (type == GeometryType::LineString) {
                auto *line = dynamic_cast<VectorLineItem *>(item);
                QVERIFY(line);
                QCOMPARE(line->pen().color(), color);
            } else {
                auto *polygon = dynamic_cast<VectorPolygonPathItem *>(item);
                QVERIFY(polygon);
                QCOMPARE(polygon->brush().color(), color);
            }
            layer->depopulateScene(&scene);
        };
        checkScene(first.get(), firstColor);
        checkScene(second.get(), secondColor);

        auto labels = first->labelConfig();
        labels.enabled = true;
        labels.color = firstColor;
        first->setLabelConfig(labels);
        // A rich-label-only change must survive even if the legacy fields match.
        labels.haloEnabled = true;
        labels.haloRadiusPx = 3.5;
        first->setLabelConfig(labels);
        // Round-trip the feature-layer payload used by ProjectSerializer,
        // reopening the same tables before applying their saved styles.
        const auto firstRecord =
            QJsonDocument::fromJson(QJsonDocument(first->toJson()).toJson()).object();
        const auto secondRecord =
            QJsonDocument::fromJson(QJsonDocument(second->toJson()).toJson()).object();
        FeatureLayer restoredFirst, restoredSecond;
        QVERIFY2(restoredFirst.openTable(gpkg, firstRecord["layerName"].toString(), &error),
                 qPrintable(error));
        QVERIFY2(restoredSecond.openTable(gpkg, secondRecord["layerName"].toString(), &error),
                 qPrintable(error));
        restoredFirst.applyJson(firstRecord);
        restoredSecond.applyJson(secondRecord);
        checkScene(&restoredFirst, firstColor);
        checkScene(&restoredSecond, secondColor);
        QCOMPARE(restoredFirst.labelConfig().toJson(), first->labelConfig().toJson());
        QCOMPARE(restoredSecond.labelConfig().toJson(), second->labelConfig().toJson());

        // Existing projects with only the legacy symbol block still open.
        QJsonObject legacy = firstRecord;
        legacy.remove("vectorStyle");
        FeatureLayer legacyLayer;
        legacyLayer.applyJson(legacy);
        QCOMPARE(legacyLayer.symbol().toJson(), first->symbol().toJson());
    }

    /**
     *
     * @brief Require rejecting a dialog after adding an unavailable scalar sublayer to restore
     * original sublayer count without undo entries.
     *
     */
    void dynamicSublayerCancelRestoresStructure()
    {
        SWMM2DResultsLayer layer;
        QUndoStack undo;
        const int before = layer.sublayers().size();
        LayerStyleDialog dialog(&layer, {}, nullptr, &undo);
        auto *sub = layer.addResultSublayer("surface:unavailable");
        QVERIFY(sub);
        dialog.reject();
        QCOMPARE(layer.sublayers().size(), before);
        QCOMPARE(undo.count(), 0);
    }
    /**
     *
     * @brief Require rejecting a dialog after adding a mesh row (a cell attribute checked in the
     * mesh panel) and editing its style to restore the original row count without undo entries,
     * as for a results row.
     *
     */
    void meshRowCancelRestoresStructure()
    {
        SWMM2DMeshLayer layer(mesh::MeshResult{});
        QUndoStack undo;
        const int before = layer.sublayers().size();
        LayerStyleDialog dialog(&layer, {}, nullptr, &undo);
        auto *row = layer.addCellSublayer("mannings");
        QVERIFY(row);
        row->fillStyle()->setFill(false);
        row->fillStyle()->setIsolines(true);
        layer.meshFillSublayer()->fillStyle()->setFilledContours(true);
        dialog.reject();
        QCOMPARE(layer.sublayers().size(), before);
        QVERIFY(!OpenSWMM::Render::ISublayerHost::findSublayer(layer, QStringLiteral("mesh.fill"))
                     ->isVisible() ||
                !layer.meshFillSublayer()->fillStyle()->filledContours());
        QCOMPARE(undo.count(), 0);
    }
    /**
     *
     * @brief Require Apply to commit scalar sublayer identity/style, later Cancel to restore that
     * checkpoint and undo/redo to remove/recreate it.
     *
     */
    void dynamicSublayerApplyCancelUndoRestoresIdentity()
    {
        SWMM2DResultsLayer layer;
        QUndoStack undo;
        const int before = layer.sublayers().size();
        LayerStyleDialog dialog(&layer, {}, nullptr, &undo);
        auto *sub = layer.addResultSublayer("surface:unavailable");
        QVERIFY(sub);
        const QString id = sub->id();
        sub->setOpacity(.37);
        sub->setVisible(false);
        sub->fillStyle()->setMissingColor(Qt::red);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QVERIFY(layer.removeResultSublayer(id));
        dialog.reject();
        auto *restored = qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(
            OpenSWMM::Render::ISublayerHost::findSublayer(layer, id));
        QVERIFY(restored);
        QCOMPARE(restored->opacity(), .37);
        QVERIFY(!restored->isVisible());
        QCOMPARE(restored->fillStyle()->missingColor(), QColor(Qt::red));
        QCOMPARE(undo.count(), 1);
        undo.undo();
        QCOMPARE(layer.sublayers().size(), before);
        undo.redo();
        restored = qobject_cast<OpenSWMM::Render::ResultScalarSublayer *>(
            OpenSWMM::Render::ISublayerHost::findSublayer(layer, id));
        QVERIFY(restored);
        QCOMPARE(restored->variableKey(), QStringLiteral("surface:unavailable"));
        QCOMPARE(restored->opacity(), .37);
    }

    /**
     *
     * @brief Require undo/redo to restore the correct property object after subject enumeration
     * order reverses.
     *
     */
    void undoTracksSubjectsByStableIdentity()
    {
        ReorderedStyleTestLayer layer;
        layer.first.amount = 1.0;
        layer.second.amount = 2.0;
        QUndoStack undo;
        LayerStyleDialog dialog(&layer, {}, nullptr, &undo);
        layer.first.amount = 10.0;
        layer.second.amount = 20.0;
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        QCOMPARE(undo.count(), 1);
        layer.reverse = true;
        undo.undo();
        QCOMPARE(layer.first.amount, 1.0);
        QCOMPARE(layer.second.amount, 2.0);
        undo.redo();
        QCOMPARE(layer.first.amount, 10.0);
        QCOMPARE(layer.second.amount, 20.0);
    }
    /**
     *
     * @brief Require a NaN class-edge draft to keep the live dialog open with no undo command,
     * then permit acceptance after correction.
     *
     */
    void invalidClassificationDraftCannotBeAccepted()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<TwoCellDepthSource>());
        layer.setCurrentTimeIndex(0);
        // The depth row presents the depth passes, whose editors its tabs show.
        QVERIFY(layer.addResultSublayer(QStringLiteral("surface:Mesh2_face_depth")));
        QUndoStack undo;
        LayerStyleDialog dialog(&layer, QStringLiteral("results2d.cellDepthFill"), nullptr, &undo);
        QTableView *table = nullptr;
        for (auto *editor : dialog.findChildren<openswmmvis::ui::ClassificationEditor *>()) {
            if (!editor->isEnabled())
                continue;
            auto *candidate = editor->findChild<QTableView *>();
            if (candidate && candidate->model()->rowCount() > 1) {
                table = candidate;
                break;
            }
        }
        QVERIFY(table);
        const QModelIndex index = table->model()->index(0, 1);
        const QString original = index.data().toString();
        QVERIFY(table->model()->setData(index, QStringLiteral("nan")));
        dialog.show();
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        QVERIFY(dialog.isVisible());
        QCOMPARE(undo.count(), 0);
        QVERIFY(table->model()->setData(index, original));
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        QVERIFY(!dialog.isVisible());
    }
    /** @brief An invalid draft on a tab the user is not looking at is brought forward when
     * OK refuses it: the Symbology tab, then the display tab that holds the editor. */
    void hiddenInvalidDraftIsRevealedOnAccept()
    {
        SWMM2DResultsLayer layer;
        layer.setSource(std::make_unique<TwoCellDepthSource>());
        layer.setCurrentTimeIndex(0);
        QVERIFY(layer.addResultSublayer(QStringLiteral("surface:Mesh2_face_depth")));
        QUndoStack undo;
        LayerStyleDialog dialog(&layer, QStringLiteral("results2d.bands"), nullptr, &undo);
        auto *panel = dialog.findChild<openswmmvis::ui::Swmm2DResultsStylePanel *>();
        QVERIFY(panel);
        auto *displays = panel->findChild<QTabWidget *>("resultDisplayTabs");
        QVERIFY(displays && displays->currentWidget()->objectName() == "resultFilledContoursTab");
        auto *bands = displays->currentWidget()->findChild<openswmmvis::ui::ClassificationEditor *>();
        auto *table = bands ? bands->findChild<QTableView *>() : nullptr;
        QVERIFY(table && table->model()->rowCount() > 1);
        QVERIFY(table->model()->setData(table->model()->index(0, 1), QStringLiteral("nan")));
        // Look elsewhere: another display tab, and the dialog's first tab.
        displays->setCurrentIndex(0);
        QTabWidget *outer = nullptr;
        for (QWidget *w = panel; w; w = w->parentWidget())
            if (auto *tabs = qobject_cast<QTabWidget *>(w))
                outer = tabs;
        QVERIFY(outer);
        outer->setCurrentIndex(0);
        QVERIFY(!outer->currentWidget()->isAncestorOf(panel));
        dialog.show();
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        QVERIFY(dialog.isVisible());
        QVERIFY(outer->currentWidget()->isAncestorOf(panel));
        QCOMPARE(displays->currentWidget()->objectName(), QStringLiteral("resultFilledContoursTab"));
        QCOMPARE(undo.count(), 0);
    }
    /**
     *
     * @brief Supply Cancel and untouched-Accept variants for external general-property
     * preservation.
     *
     */
    void externalGeneralChangesArePreserved_data()
    {
        QTest::addColumn<bool>("accept");
        QTest::newRow("cancel") << false;
        QTest::newRow("accept-untouched") << true;
    }
    /**
     *
     * @brief Require externally changed name/visibility/opacity to survive dialog closure without
     * an undo command when its general controls were untouched.
     *
     */
    void externalGeneralChangesArePreserved()
    {
        QFETCH(bool, accept);
        GeneralStyleTestLayer layer("Original");
        QUndoStack undo;
        LayerStyleDialog dialog(&layer, {}, nullptr, &undo);
        layer.setName("External name");
        layer.setVisible(false);
        layer.setOpacity(0.47);
        dialog.findChild<QDialogButtonBox *>()
            ->button(accept ? QDialogButtonBox::Ok : QDialogButtonBox::Cancel)
            ->click();
        QCOMPARE(layer.name(), QStringLiteral("External name"));
        QVERIFY(!layer.isVisible());
        QCOMPARE(layer.opacity(), 0.47);
        QCOMPARE(undo.count(), 0);
    }
    /**
     *
     * @brief Require Apply with untouched general opacity to preserve the full stored fractional
     * value.
     *
     */
    void untouchedGeneralOpacityRetainsPrecision()
    {
        GeneralStyleTestLayer layer("Precision");
        layer.setOpacity(0.6543210987654);
        LayerStyleDialog dialog(&layer);
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(layer.opacity(), 0.6543210987654);
    }
    /**
     *
     * @brief Require a general layer-name edit to create one reversible command even without
     * style subjects.
     *
     */
    void generalEditIsUndoableWithoutStyleSubjects()
    {
        GeneralStyleTestLayer layer("Original");
        QUndoStack undo;
        LayerStyleDialog dialog(&layer, {}, nullptr, &undo);
        QLineEdit *name = nullptr;
        for (auto *candidate : dialog.findChildren<QLineEdit *>())
            if (candidate->text() == "Original") {
                name = candidate;
                break;
            }
        QVERIFY(name);
        name->setText("Accepted name");
        dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        QCOMPARE(layer.name(), QStringLiteral("Accepted name"));
        QCOMPARE(undo.count(), 1);
        undo.undo();
        QCOMPARE(layer.name(), QStringLiteral("Original"));
        undo.redo();
        QCOMPARE(layer.name(), QStringLiteral("Accepted name"));
    }
    /**
     *
     * @brief Supply Cancel button, Escape, window close and reject API closure paths.
     *
     */
    void cancelPathsRestorePreview_data()
    {
        QTest::addColumn<QString>("path");
        QTest::newRow("button") << QStringLiteral("button");
        QTest::newRow("escape") << QStringLiteral("escape");
        QTest::newRow("window-close") << QStringLiteral("close");
        QTest::newRow("reject-api") << QStringLiteral("reject");
    }
    /**
     *
     * @brief Require every cancellation path to restore preview color and create no undo entries.
     * Shows native dialog and delivers the selected closure event; requires GUI support.
     *
     */
    void cancelPathsRestorePreview()
    {
        QFETCH(QString, path);
        SWMM2DResultsLayer layer;
        QUndoStack undo;
        auto *style = layer.contourBandSublayer()->bandStyle();
        const QColor original = style->lowColor();
        LayerStyleDialog dialog(&layer, {}, nullptr, &undo);
        dialog.show();
        style->setLowColor(QColor("#d34a7f"));
        if (path == "button")
            dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Cancel)->click();
        else if (path == "escape")
            QTest::keyClick(&dialog, Qt::Key_Escape);
        else if (path == "close")
            dialog.close();
        else
            dialog.reject();
        QCOMPARE(style->lowColor(), original);
        QCOMPARE(undo.count(), 0);
    }
    /**
     *
     * @brief Require Apply then further preview/Cancel to retain one committed color transaction
     * reversible to the original.
     *
     */
    void applyThenCancelHasSingleReversibleCommit()
    {
        SWMM2DResultsLayer layer;
        QUndoStack undo;
        auto *style = layer.contourBandSublayer()->bandStyle();
        const QColor original = style->lowColor();
        LayerStyleDialog dialog(&layer, {}, nullptr, &undo);
        auto *buttons = dialog.findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        style->setLowColor(QColor("#d34a7f"));
        buttons->button(QDialogButtonBox::Apply)->click();
        style->setLowColor(QColor("#1c527e"));
        buttons->button(QDialogButtonBox::Cancel)->click();
        QCOMPARE(style->lowColor(), QColor("#d34a7f"));
        QCOMPARE(undo.count(), 1);
        undo.undo();
        QCOMPARE(style->lowColor(), original);
        undo.redo();
        QCOMPARE(style->lowColor(), QColor("#d34a7f"));
    }
    /**
     *
     * @brief Require repeated Apply plus Ok to coalesce into one undo transaction from original
     * to final color.
     *
     */
    void repeatedApplyAndAcceptAreOneTransaction()
    {
        SWMM2DResultsLayer layer;
        QUndoStack undo;
        auto *style = layer.contourBandSublayer()->bandStyle();
        const QColor original = style->lowColor();
        LayerStyleDialog dialog(&layer, {}, nullptr, &undo);
        auto *buttons = dialog.findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        style->setLowColor(QColor("#d34a7f"));
        buttons->button(QDialogButtonBox::Apply)->click();
        style->setLowColor(QColor("#1c527e"));
        buttons->button(QDialogButtonBox::Apply)->click();
        buttons->button(QDialogButtonBox::Ok)->click();
        QCOMPARE(undo.count(), 1);
        undo.undo();
        QCOMPARE(style->lowColor(), original);
        undo.redo();
        QCOMPARE(style->lowColor(), QColor("#1c527e"));
    }
    /**
     *
     * @brief Require destruction of the edited layer to hide/disable its open style dialog
     * safely.
     *
     */
    void deletedLayerDisablesEditor()
    {
        auto layer = std::make_unique<SWMM2DResultsLayer>();
        QUndoStack undo;
        LayerStyleDialog dialog(layer.get(), {}, nullptr, &undo);
        dialog.show();
        layer.reset();
        QVERIFY(!dialog.isEnabled());
        QVERIFY(!dialog.isVisible());
    }
    /**
     *
     * @brief Require destruction of the borrowed undo stack to hide/disable the open style dialog
     * safely.
     *
     */
    void deletedUndoOwnerClosesSafely()
    {
        SWMM2DResultsLayer layer;
        auto undo = std::make_unique<QUndoStack>();
        LayerStyleDialog dialog(&layer, {}, nullptr, undo.get());
        dialog.show();
        undo.reset();
        QVERIFY(!dialog.isEnabled());
        QVERIFY(!dialog.isVisible());
    }
};
QTEST_MAIN(TestLayerStyleDialogTransactions)
#include "test_layerstyledialog_transactions.moc"
