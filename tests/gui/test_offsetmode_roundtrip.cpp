/**
 * @file      test_offsetmode_roundtrip.cpp
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @brief     Open → Save must preserve what the user authored: the LINK_OFFSETS
 *         convention of every offset/crest and the From/To orientation of
 *         adverse-slope conduits.
 *
 *         The engine normalizes both at open (elevations become depths;
 *         adverse conduits are reversed for DYNWAVE/FV). Before the fix the
 *         GUI saved the live context verbatim, so an ELEVATION deck came back
 *         with depths under an ELEVATION header (clamped to 0 on the next
 *         open) and adverse conduits pointed the other way in the file.
 *         Legacy SWMM-GUI never showed either because it exports its own
 *         object model (Uexport.pas).
 *
 *         Fixture: offset_authored_fixture.inp — LINK_OFFSETS ELEVATION;
 *           C_ADV J1(10)→J2(12) adverse, offsets 10.5/12.25, InitFlow 0.75,
 *                 losses 0.1/0.2; C_OK J2→J3 12.5/11.0;
 *           OR1 offset 11.5, W1 crest 12.0, L1 offset 11.25 (all from J3=11).
 *         Output is written next to the fixture (reviewable, CLAUDE.md §4.1).
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "layers/annotationfeatures.h"
#include "layers/swmmmodellayer.h"
#include "map/swmmlayeritem.h"
#include "render/renderers/graduatedrenderer.h"
#include "render/symbollayer.h"
#include "render/symbolstyle.h"
#include "ui/linkoffsetdisplay.h"
#include "ui/panels/swmmattributetablemodel.h"
#include "ui/properties/swmmlinkpropertyadapter.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QPainter>
#include <QString>
#include <QStringList>
#include <QTest>

#include <algorithm>
#include <memory>
#include <optional>

#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_nodes.h>

namespace
{

/**
 *
 * @brief Select SWMMVIS_GUI_TEST_DATA or current-directory dot for offset round-trip fixtures.
 * @return Owned unvalidated directory, used for both readable input and writable output.
 *
 */
QString dataDir()
{
    return qEnvironmentVariable("SWMMVIS_GUI_TEST_DATA", QStringLiteral("."));
}

/**
 *
 * @brief Load a named offset fixture/output INP into a caller-owned layer.
 * @param file Borrowed filename joined through QDir::filePath under dataDir.
 * @return Unique loaded layer/engine or nullptr after failed-load cleanup. Requires
 * GUI-thread use; warnings/errors are discarded and no file is saved by this helper.
 *
 */
std::unique_ptr<SWMMModelLayer> openLayer(const QString &file)
{
    auto layer = std::make_unique<SWMMModelLayer>(QDir(dataDir()).filePath(file), nullptr);
    QList<QString> warnings, errors;
    if (!layer->loadModel(warnings, errors))
        return nullptr;
    return layer;
}

//! Whitespace-split row of `section` whose first token is `id`.
/**
 *
 * @brief Read the first matching fixture INP row within a named section.
 * @param path Borrowed readable UTF-8 text file path; the entire file is loaded.
 * @param section Borrowed exact case-sensitive section token without brackets.
 * Section headers are recognized by a bracketed-token prefix after trimming.
 * @param id Borrowed exact case-sensitive first row token.
 * @return Owned fields split only on ASCII space with empty parts skipped, or empty
 * on open/match failure. Tabs, quoted fields and inline comments are not parsed;
 * whole comment/blank rows are ignored. No input changes or retained references.
 *
 */
QStringList row(const QString &path, const QString &section, const QString &id)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    bool inside = false;
    for (const QString &raw : QString::fromUtf8(f.readAll()).split('\n')) {
        const QString line = raw.trimmed();
        if (line.startsWith('[')) {
            inside = line.startsWith(QStringLiteral("[%1]").arg(section));
            continue;
        }
        if (!inside || line.isEmpty() || line.startsWith(';'))
            continue;
        const QStringList c = line.split(' ', Qt::SkipEmptyParts);
        if (!c.isEmpty() && c.first() == id)
            return c;
    }
    return {};
}

/**
 *
 * @brief Copy a node ID for authored-orientation comparison.
 * @param e Borrowed valid engine containing the fixture.
 * @param idx Zero-based node index; negative means absent. Positive invalid indices
 * are delegated to swmm_node_id and Qt null-string conversion.
 * @return Owned UTF-8 identifier or empty when absent; no node or engine mutation.
 *
 */
QString nodeName(SWMM_Engine e, int idx)
{
    return idx >= 0 ? QString::fromUtf8(swmm_node_id(e, idx)) : QString();
}

} // namespace

class TestOffsetModeRoundTrip : public QObject
{
    Q_OBJECT

private slots:

    //! After open the edit context shows the authored J1→J2, not the solver's
    //! reversed J2→J1, and the offsets traveled back with their nodes.
    void adverseConduitLoadsWithAuthoredOrientation()
    {
        auto layer = openLayer(QStringLiteral("offset_authored_fixture.inp"));
        QVERIFY(layer);
        SWMM_Engine e = layer->engine();
        const int idx = layer->linkIndex(QStringLiteral("C_ADV"));
        QVERIFY(idx >= 0);

        int from = -1, to = -1;
        swmm_link_get_from_node(e, idx, &from);
        swmm_link_get_to_node(e, idx, &to);
        QCOMPARE(nodeName(e, from), QStringLiteral("J1"));
        QCOMPARE(nodeName(e, to), QStringLiteral("J2"));
        QCOMPARE(layer->linkFromNodeIdx(idx), from);
        QCOMPARE(layer->linkToNodeIdx(idx), to);

        double up = 0, dn = 0;
        swmm_link_get_offset_up(e, idx, &up);
        swmm_link_get_offset_dn(e, idx, &dn);
        QCOMPARE(up, 0.5);  // 10.5 − 10
        QCOMPARE(dn, 0.25); // 12.25 − 12
        // InitFlow (q0) has no C-API getter — swmm_link_get_initial_flow reads
        // the live flow state, which is 0 before a run. Its restored sign is
        // asserted through the file in saveWithoutEditsPreservesAuthoredForm.
    }

    //! The editors present offsets in the file's convention: elevations here.
    void editorsShowElevationsInElevationMode()
    {
        auto layer = openLayer(QStringLiteral("offset_authored_fixture.inp"));
        QVERIFY(layer);
        SWMM_Engine e = layer->engine();
        QVERIFY(linkoffsetdisplay::elevationMode(e));

        double v = 0;
        linkoffsetdisplay::getOffsetUp(e, layer->linkIndex(QStringLiteral("C_OK")), &v);
        QCOMPARE(v, 12.5);
        linkoffsetdisplay::getOffsetDn(e, layer->linkIndex(QStringLiteral("C_OK")), &v);
        QCOMPARE(v, 11.0);
        linkoffsetdisplay::getCrestHeight(e, layer->linkIndex(QStringLiteral("W1")), &v);
        QCOMPARE(v, 12.0);
        linkoffsetdisplay::getOffsetUp(e, layer->linkIndex(QStringLiteral("OR1")), &v);
        QCOMPARE(v, 11.5);

        // An elevation typed back lands as a depth in the store.
        const int ok = layer->linkIndex(QStringLiteral("C_OK"));
        QCOMPARE(linkoffsetdisplay::setOffsetUp(e, ok, 13.0), SWMM_OK);
        swmm_link_get_offset_up(e, ok, &v);
        QCOMPARE(v, 1.0);
        // Below the invert clamps to 0 (legacy GetOffsetDepth).
        QCOMPARE(linkoffsetdisplay::setOffsetUp(e, ok, 9.0), SWMM_OK);
        swmm_link_get_offset_up(e, ok, &v);
        QCOMPARE(v, 0.0);
    }

    //! Save with no edits reproduces the authored file: elevations under the
    //! ELEVATION header, J1→J2 with its own offsets, losses and InitFlow.
    void saveWithoutEditsPreservesAuthoredForm()
    {
        auto layer = openLayer(QStringLiteral("offset_authored_fixture.inp"));
        QVERIFY(layer);
        const QString out = QDir(dataDir()).filePath(QStringLiteral("offset_authored_out.inp"));
        QCOMPARE(swmm_model_write(layer->engine(), out.toUtf8().constData()), 0);

        QCOMPARE(row(out, "OPTIONS", "LINK_OFFSETS").value(1), QStringLiteral("ELEVATION"));

        const QStringList adv = row(out, "CONDUITS", "C_ADV");
        QVERIFY(adv.size() >= 8);
        QCOMPARE(adv.at(1), QStringLiteral("J1"));
        QCOMPARE(adv.at(2), QStringLiteral("J2"));
        QCOMPARE(adv.at(5).toDouble(), 10.5);
        QCOMPARE(adv.at(6).toDouble(), 12.25);
        QCOMPARE(adv.at(7).toDouble(), 0.75);

        const QStringList ok = row(out, "CONDUITS", "C_OK");
        QCOMPARE(ok.at(5).toDouble(), 12.5);
        QCOMPARE(ok.at(6).toDouble(), 11.0);

        QCOMPARE(row(out, "ORIFICES", "OR1").at(4).toDouble(), 11.5);
        QCOMPARE(row(out, "WEIRS", "W1").at(4).toDouble(), 12.0);
        QCOMPARE(row(out, "OUTLETS", "L1").at(3).toDouble(), 11.25);

        const QStringList loss = row(out, "LOSSES", "C_ADV");
        QCOMPARE(loss.at(1).toDouble(), 0.1);
        QCOMPARE(loss.at(2).toDouble(), 0.2);

        // And a second open of the written file sees the same depths.
        auto again = openLayer(QStringLiteral("offset_authored_out.inp"));
        QVERIFY(again);
        double up = 0;
        swmm_link_get_offset_up(again->engine(), again->linkIndex(QStringLiteral("C_OK")), &up);
        QCOMPARE(up, 0.5);
    }

    //! Toggle to DEPTH + "Yes" keeps the physics: file offsets become depths.
    //! Toggle + "No" keeps the numbers: the old elevation 12.5 is now a depth.
    void togglePromptSemanticsMatchLegacy()
    {
        auto layer = openLayer(QStringLiteral("offset_authored_fixture.inp"));
        QVERIFY(layer);
        SWMM_Engine e = layer->engine();
        const int ok = layer->linkIndex(QStringLiteral("C_OK"));

        QCOMPARE(swmm_options_set(e, "LINK_OFFSETS", "DEPTH"), 0);
        layer->convertLinkOffsets(/*toElevation*/ false, /*convertValues*/ true);
        double up = 0;
        swmm_link_get_offset_up(e, ok, &up);
        QCOMPARE(up, 0.5);
        linkoffsetdisplay::getOffsetUp(e, ok, &up);
        QCOMPARE(up, 0.5);

        const QString out =
            QDir(dataDir()).filePath(QStringLiteral("offset_authored_depth_out.inp"));
        QCOMPARE(swmm_model_write(e, out.toUtf8().constData()), 0);
        QCOMPARE(row(out, "OPTIONS", "LINK_OFFSETS").value(1), QStringLiteral("DEPTH"));
        QCOMPARE(row(out, "CONDUITS", "C_OK").at(5).toDouble(), 0.5);

        // Back to ELEVATION, answering "No": the depth 0.5 is now read as an
        // elevation 0.5, which is below the invert → clamped to 0.
        QCOMPARE(swmm_options_set(e, "LINK_OFFSETS", "ELEVATION"), 0);
        layer->convertLinkOffsets(true, false);
        swmm_link_get_offset_up(e, ok, &up);
        QCOMPARE(up, 0.0);

        // And ELEVATION → DEPTH answering "No": elevation 12.0 (0 + J2 invert)
        // becomes a depth of 12.0.
        QCOMPARE(swmm_options_set(e, "LINK_OFFSETS", "DEPTH"), 0);
        layer->convertLinkOffsets(false, false);
        swmm_link_get_offset_up(e, ok, &up);
        QCOMPARE(up, 12.0);
    }

    //! 2026-09-03 — the labels must say what the value IS. In ELEVATION mode
    //! the property browser and the attribute table both show elevations
    //! (linkoffsetdisplay adds the end-node invert), so "Inlet/Outlet Offset"
    //! and "Upstream/Downstream Offset" read "… Elevation" instead.
    void offsetLabelsFollowTheOffsetMode()
    {
        auto layer = openLayer(QStringLiteral("offset_authored_fixture.inp"));
        QVERIFY(layer);
        SWMM_Engine e = layer->engine();
        QVERIFY(linkoffsetdisplay::elevationMode(e));

        // ---- Property browser ------------------------------------------
        SWMMLinkPropertyAdapter conduit(e, QStringLiteral("C_OK"));
        QVERIFY(conduit.displayLabelFor(QStringLiteral("offsetUp"))
                    .startsWith(QStringLiteral("Inlet Elevation")));
        QVERIFY(conduit.displayLabelFor(QStringLiteral("offsetDn"))
                    .startsWith(QStringLiteral("Outlet Elevation")));
        // Orifices carry a single offset — no side qualifier.
        SWMMLinkPropertyAdapter orifice(e, QStringLiteral("OR1"));
        QVERIFY(orifice.displayLabelFor(QStringLiteral("offset"))
                    .startsWith(QStringLiteral("Elevation")));
        // The unit suffix survives.
        QVERIFY(conduit.displayLabelFor(QStringLiteral("offsetUp")).contains('('));

        // ---- Attribute table -------------------------------------------
        SWMMAttributeTableModel model;
        model.setSource(layer.get(), SWMMModelLayer::CatConduits);
        const auto headerFor = [&model](const QString &setter) {
            const auto specs = model.columnSpecs();
            for (int c = 0; c < specs.size(); ++c)
                if (specs[c].setter == setter)
                    return model.headerData(c, Qt::Horizontal, Qt::DisplayRole).toString();
            return QString();
        };
        QVERIFY(headerFor(QStringLiteral("link_offset_up"))
                    .startsWith(QStringLiteral("Upstream Elevation")));
        QVERIFY(headerFor(QStringLiteral("link_offset_dn"))
                    .startsWith(QStringLiteral("Downstream Elevation")));

        // ---- Flip to DEPTH: both surfaces go back to "Offset" ----------
        QCOMPARE(swmm_options_set(e, "LINK_OFFSETS", "DEPTH"), 0);
        QVERIFY(!linkoffsetdisplay::elevationMode(e));
        QVERIFY(conduit.displayLabelFor(QStringLiteral("offsetUp"))
                    .startsWith(QStringLiteral("Inlet Offset")));
        QVERIFY(conduit.displayLabelFor(QStringLiteral("offsetDn"))
                    .startsWith(QStringLiteral("Outlet Offset")));
        QVERIFY(
            orifice.displayLabelFor(QStringLiteral("offset")).startsWith(QStringLiteral("Offset")));
        // Headers resolve at render time, so no schema rebuild is needed.
        QVERIFY(headerFor(QStringLiteral("link_offset_up"))
                    .startsWith(QStringLiteral("Upstream Offset")));
        QVERIFY(headerFor(QStringLiteral("link_offset_dn"))
                    .startsWith(QStringLiteral("Downstream Offset")));
    }

    //! Plan O4: a map label on an offset reads as the attribute table shows it (an elevation in
    //! ELEVATION mode) and follows a mode change, which edits no stored value. identifyByName
    //! keeps the stored depth, which theming and plugins read.
    void mapLabelsShowOffsetsInTheOffsetMode()
    {
        auto layer = openLayer(QStringLiteral("offset_authored_fixture.inp"));
        QVERIFY(layer);
        auto config = layer->labelConfig();
        config.enabled = true;
        config.fieldName = QStringLiteral("inletOffset");
        layer->setLabelConfig(config);

        const int ok = layer->linkIndex(QStringLiteral("C_OK"));
        SWMMLayerItem::LabelTextCache cache;
        const auto label = [&] {
            QImage image(64, 64, QImage::Format_ARGB32_Premultiplied);
            QPainter painter(&image);
            SWMMLayerItem::paintLabels(painter, *layer, cache, 1.0e6, 1.0, [](const QPointF &) {
                return std::optional<QPointF>(QPointF(32.0, 32.0));
            });
            return cache.text[1].value(ok);
        };
        QCOMPARE(label(), QStringLiteral("12.5"));
        QCOMPARE(layer->identifyByName(QStringLiteral("C_OK"))
                     .value(QStringLiteral("inletOffset"))
                     .toDouble(),
                 0.5);

        // Convert to DEPTH: the option flip alone (SWMMVisProjectWindow::applyOffsetModeChange).
        QCOMPARE(swmm_options_set(layer->engine(), "LINK_OFFSETS", "DEPTH"), 0);
        layer->convertLinkOffsets(/*toElevation*/ false, /*convertValues*/ true);
        QCOMPARE(label(), QStringLiteral("0.5"));
    }

    //! Plan O4-T / O4-R: theming on an offset follows the mode, and a mode switch classifies it
    //! again. elevation_offsets/elevation_mode.inp: C1, C2, C3 leave J1 (100), J2 (98), J3 (97)
    //! at inlet elevations 101, 98, 97, stored as depths 1, 0, 0.
    void offsetThemingFollowsTheOffsetMode()
    {
        auto layer = openLayer(QStringLiteral("elevation_offsets/elevation_mode.inp"));
        QVERIFY(layer);
        auto graduated = std::make_unique<OpenSWMM::Render::GraduatedRenderer>();
        graduated->setClassifyAttribute(QStringLiteral("inletOffset"));
        using namespace OpenSWMM::Render;
        SymbolLayer line; // the per-feature color is read from the symbol's first layer
        line.kind = SymbolLayerKind::SimpleLine;
        SymbolProps::writeColor(line.props, QStringLiteral("color"), Qt::gray);
        graduated->setBaseSymbol(SymbolStyle{{line}});
        const OpenSWMM::Render::GraduatedRenderer *g = graduated.get();
        layer->setKindRenderer(SWMMModelLayer::CatConduits, std::move(graduated));

        const auto topBreak = [g] {
            const QVector<double> &b = g->lastBreaks();
            return b.isEmpty() ? qQNaN() : *std::max_element(b.cbegin(), b.cend());
        };
        const int c1 = layer->linkIndex(QStringLiteral("C1"));
        const int c3 = layer->linkIndex(QStringLiteral("C3"));
        const auto colorsDiffer = [&] {
            return layer->featureColor(SWMMModelLayer::CatConduits, c1) !=
                   layer->featureColor(SWMMModelLayer::CatConduits, c3);
        };
        QVERIFY2(topBreak() > 90.0, qPrintable(QString::number(topBreak())));
        QVERIFY(colorsDiffer());

        // Convert to DEPTH: the stored depths stay, the themed values become depths.
        QCOMPARE(swmm_options_set(layer->engine(), "LINK_OFFSETS", "DEPTH"), 0);
        layer->convertLinkOffsets(/*toElevation*/ false, /*convertValues*/ true);
        QVERIFY2(topBreak() < 2.0, qPrintable(QString::number(topBreak())));
        QVERIFY(colorsDiffer());
    }

    //! Plan O4-A: a text annotation linked to a link shows its offsets as the table does.
    void annotationsShowOffsetsInTheOffsetMode()
    {
        auto layer = openLayer(QStringLiteral("offset_authored_fixture.inp"));
        QVERIFY(layer);
        const QJsonObject ref{{QStringLiteral("name"), QStringLiteral("C_OK")},
                              {QStringLiteral("category"), int(SWMMModelLayer::CatConduits)}};
        const auto text = [&] {
            AnnotationFeatures::Feature f;
            return AnnotationFeatures::resolve(layer.get(), ref, f)
                       ? AnnotationFeatures::evaluate(QStringLiteral("{inletOffset}"), f)
                       : QStringLiteral("unresolved");
        };
        QCOMPARE(text(), QStringLiteral("12.5"));

        QCOMPARE(swmm_options_set(layer->engine(), "LINK_OFFSETS", "DEPTH"), 0);
        layer->convertLinkOffsets(/*toElevation*/ false, /*convertValues*/ true);
        QCOMPARE(text(), QStringLiteral("0.5"));
    }
};

QTEST_MAIN(TestOffsetModeRoundTrip)
#include "test_offsetmode_roundtrip.moc"
