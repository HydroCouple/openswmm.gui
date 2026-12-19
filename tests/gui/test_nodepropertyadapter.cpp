/**
 * @file      test_nodepropertyadapter.cpp
 * @brief     Slice DB round-trip tests for SWMMNodePropertyAdapter and its
 *         four type-aware subclasses (Junction / Outfall / Storage /
 *         Divider). Exercises:
 *           - The depth/elev/area scalar block that already shipped in
 *             Slice Z.5.3 (regression cover, no behavior change here).
 *           - X / Y coord getters reading via `swmm_spatial_get_node_coord`.
 *           - The `coordChangeRequested` signal fired by setXCoord /
 *             setYCoord when the new value differs from the cached coord.
 *           - Read-only summary metadata, zero pre-run statistics and the
 *             unresolved topology degree default.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/properties/swmmnodepropertyadapter.h"

#include <openswmm/engine/openswmm_engine.h>
#include <openswmm/engine/openswmm_initial_quality.h> // Initial-quality UI round
#include <openswmm/engine/openswmm_links.h>
#include <openswmm/engine/openswmm_nodes.h>
#include <openswmm/engine/openswmm_pollutants.h> // Initial-quality UI round
#include <openswmm/engine/openswmm_spatial.h>
#include <openswmm/engine/openswmm_subcatchments.h> // G5 — groundwater sources
#include <openswmm/engine/openswmm_tables.h>        // Slice AG.4 — storage curve

#include <QObject>
#include <QSignalSpy>
#include <QTest>

#include <array>
#include <utility>

class TestNodePropertyAdapter : public QObject
{
    Q_OBJECT

private:
    // Build a tiny fixture with one junction (J1) sitting at (10, 20)
    // and an outfall (O1) at (30, 40). No link or resolved topology is added.
    /**
     *
     * @brief Allocate an editing-only junction/outfall fixture with coordinates and elevations.
     * @return Owned engine to destroy, or nullptr on allocation failure. Setup API
     * statuses are unchecked. J1 is at (10,20), invert 100/max depth five; O1 is at
     * (30,40), invert 95, in the engine authored units. No conduit is added, topology
     * is not initialized and no files or simulation results are created.
     *
     */
    SWMM_Engine buildFixture()
    {
        SWMM_Engine e = swmm_engine_new();
        if (!e)
            return nullptr;
        swmm_node_add(e, "J1", 0); // 0 = Junction
        swmm_node_add(e, "O1", 1); // 1 = Outfall
        const int jIdx = swmm_node_index(e, "J1");
        const int oIdx = swmm_node_index(e, "O1");
        swmm_node_set_invert_elev(e, jIdx, 100.0);
        swmm_node_set_max_depth(e, jIdx, 5.0);
        swmm_node_set_invert_elev(e, oIdx, 95.0);
        swmm_spatial_set_node_coord(e, jIdx, 10.0, 20.0);
        swmm_spatial_set_node_coord(e, oIdx, 30.0, 40.0);
        return e;
    }

    // J1 —C1— MID —C2— O1, with MID flagged as a virtual junction. The two
    // conduits are default-constructed, so they satisfy the virtual-junction
    // rules (identical cross-section, zero offsets, exactly two conduits, no
    // 2D coupling) without any further setup.
    /**
     *
     * @brief Allocate J1-C1-MID-C2-O1 with MID flagged as virtual.
     * @return Owned editing engine or nullptr on allocation/virtual-flag refusal;
     * the refused handle is destroyed. Earlier node/link/setter statuses are unchecked.
     * Default conduit geometry and zero offsets supply the virtual-junction fixture
     * preconditions; no simulation or IO.
     *
     */
    SWMM_Engine buildVirtualJunctionFixture()
    {
        SWMM_Engine e = swmm_engine_new();
        if (!e)
            return nullptr;
        swmm_node_add(e, "J1", 0);
        swmm_node_add(e, "MID", 0);
        swmm_node_add(e, "O1", 1);
        const int jIdx = swmm_node_index(e, "J1");
        const int mIdx = swmm_node_index(e, "MID");
        const int oIdx = swmm_node_index(e, "O1");
        swmm_node_set_invert_elev(e, jIdx, 100.0);
        swmm_node_set_invert_elev(e, mIdx, 97.5);
        swmm_node_set_invert_elev(e, oIdx, 95.0);

        swmm_link_add(e, "C1", 0); // 0 = conduit
        swmm_link_add(e, "C2", 0);
        swmm_link_set_nodes(e, swmm_link_index(e, "C1"), jIdx, mIdx);
        swmm_link_set_nodes(e, swmm_link_index(e, "C2"), mIdx, oIdx);

        if (swmm_node_set_virtual(e, mIdx, 1) != 0) {
            swmm_engine_destroy(e);
            return nullptr;
        }
        return e;
    }

private slots:
    void junctionStorageAreaUsesTheAuthoritativeEngineProperty()
    {
        const auto e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter adapter(e, QStringLiteral("J1"));
        QSignalSpy changed(&adapter, &SWMMNodePropertyAdapter::changed);
        QVERIFY(adapter.setProperty("storageArea", 0.125));
        QCOMPARE(adapter.storageArea(), 0.125);
        double value = 0;
        QCOMPARE(swmm_node_get_storage_area(e, 0, &value), 0);
        QCOMPARE(value, 0.125);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(adapter.nodeKind(), SWMMNodePropertyAdapter::Junction);
        QCOMPARE(swmm_node_set_storage_area(e, 0, -1), SWMM_ERR_BADPARAM);
        QCOMPARE(adapter.storageArea(), 0.125);
        swmm_engine_destroy(e);
    }

    /**
     *
     * @brief Require an unchanged compound initial-quality property assignment to remain silent
     * and wroteChanges to emit one notification.
     * Exercises the ref notification contract without actually editing a quality row.
     *
     */
    void initialQualityFocusOutOnlyNotifiesRealWrites()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter adapter(e, QStringLiteral("J1"));
        const auto property =
            adapter.metaObject()->property(adapter.metaObject()->indexOfProperty("initialQuality"));
        QVERIFY(property.isValid());
        QSignalSpy changed(&adapter, &SWMMNodePropertyAdapter::changed);
        auto ref = adapter.initialQualityRef();
        QVERIFY(property.write(&adapter, QVariant::fromValue(ref)));
        QCOMPARE(changed.count(), 0); // an unchanged focus-out assignment
        ref.wroteChanges = true;
        QVERIFY(property.write(&adapter, QVariant::fromValue(ref)));
        QCOMPARE(changed.count(), 1); // includes Cancel after partial writes
        swmm_engine_destroy(e);
    }

    // ====================================================================
    // 1D↔2D coupling rows ([2D_NODE_COUPLING], fine-scale coupling §7.1)
    // ====================================================================

    /**
     *
     * @brief Require junction/outfall coupling defaults and authored structure fields to
     * round-trip, blank clearing and invalid node-kind refusal.
     * Checks coupleable off/on restores the junction default and outfall spread/relaxation
     * fields.
     *
     */
    void coupling2DRowsRoundTripThroughTheEngine()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter j(e, QStringLiteral("J1"));
        // Class default: a junction couples as a manhole, unauthored.
        QVERIFY(j.coupleable());
        QCOMPARE(j.couplingType(), SWMMNodePropertyAdapter::MANHOLE);
        QVERIFY(j.couplingDiameter().isEmpty());

        j.setCouplingType(SWMMNodePropertyAdapter::GRATE);
        j.setCouplingStructureArea(QStringLiteral("0.18"));
        j.setCouplingPerimeter(QStringLiteral("1.8"));
        j.setCouplingCrest(SWMMNodePropertyAdapter::MESH_BED);
        j.setCouplingCoeffs(SWMMNodePropertyAdapter::RUBINATO2017);
        QCOMPARE(j.couplingType(), SWMMNodePropertyAdapter::GRATE);
        QCOMPARE(j.couplingStructureArea(), QStringLiteral("0.18"));
        QCOMPARE(j.couplingPerimeter(), QStringLiteral("1.8"));
        QCOMPARE(j.couplingCrest(), SWMMNodePropertyAdapter::MESH_BED);
        QCOMPARE(j.couplingCoeffs(), SWMMNodePropertyAdapter::RUBINATO2017);

        // Blank clears a parameter; a type an outfall-only junction may not
        // take is refused and the row keeps its value.
        j.setCouplingPerimeter(QString());
        QVERIFY(j.couplingPerimeter().isEmpty());
        j.setCouplingType(SWMMNodePropertyAdapter::OUTFALL_2D);
        QCOMPARE(j.couplingType(), SWMMNodePropertyAdapter::GRATE);

        // Not coupleable → NONE (authored); back on → the class default.
        j.setCoupleable(false);
        QCOMPARE(j.couplingType(), SWMMNodePropertyAdapter::NOT_COUPLEABLE);
        j.setCoupleable(true);
        QCOMPARE(j.couplingType(), SWMMNodePropertyAdapter::MANHOLE);

        SWMMOutfallPropertyAdapter o(e, QStringLiteral("O1"));
        QCOMPARE(o.couplingType(), SWMMNodePropertyAdapter::OUTFALL_2D);
        o.setCouplingSpread(QStringLiteral("3"));
        o.setCouplingTailwaterRelax(QStringLiteral("10"));
        QCOMPARE(o.couplingSpread(), QStringLiteral("3"));
        QCOMPARE(o.couplingTailwaterRelax(), QStringLiteral("10"));
        swmm_engine_destroy(e);
    }

    /**
     * @brief Require the WEIR_ORIFICE regularization head to round-trip like the other
     * parameter rows: authored text back, blank clears.
     */
    void couplingHEpsRoundTrips()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter j(e, QStringLiteral("J1"));
        QVERIFY(j.couplingHEps().isEmpty());
        QVERIFY(j.metaObject()->indexOfProperty("couplingHEps") >= 0);
        j.setCouplingHEps(QStringLiteral("0.03"));
        QCOMPARE(j.couplingHEps(), QStringLiteral("0.03"));
        QCOMPARE(j.couplingParam(QStringLiteral("H_EPS")), QStringLiteral("0.03"));
        j.setCouplingHEps(QString());
        QVERIFY(j.couplingHEps().isEmpty());
        swmm_engine_destroy(e);
    }

    /**
     * @brief Require the sealed-lid blowout duration to round-trip as the engine's clock text on
     * junction, storage and divider adapters; blank restores the 2D option.
     */
    void couplingBlowoutDurationRoundTrips()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter j(e, QStringLiteral("J1"));
        QVERIFY(j.couplingBlowoutDuration().isEmpty());
        QVERIFY(j.metaObject()->indexOfProperty("couplingBlowoutDuration") >= 0);
        QCOMPARE(j.displayLabelFor(QStringLiteral("couplingBlowoutDuration")),
                 QStringLiteral("2D Blowout Duration (h:mm:ss)"));
        j.setCouplingBlowoutDuration(QStringLiteral("6:30"));
        QCOMPARE(j.couplingBlowoutDuration(), QStringLiteral("06:30:00"));
        j.setCouplingBlowoutDuration(QStringLiteral("0"));
        QCOMPARE(j.couplingBlowoutDuration(), QStringLiteral("00:00:00"));
        j.setCouplingBlowoutDuration(QString());
        QVERIFY(j.couplingBlowoutDuration().isEmpty());
        QVERIFY(SWMMStoragePropertyAdapter::staticMetaObject.indexOfProperty(
                    "couplingBlowoutDuration") >= 0);
        QVERIFY(SWMMDividerPropertyAdapter::staticMetaObject.indexOfProperty(
                    "couplingBlowoutDuration") >= 0);
        QVERIFY(SWMMOutfallPropertyAdapter::staticMetaObject.indexOfProperty(
                    "couplingBlowoutDuration") < 0);
        swmm_engine_destroy(e);
    }

    /**
     * @brief Require every [2D_NODE_COUPLING] key to map to one Q_PROPERTY and back, and the
     * Properties labels to come from the table shared with the attribute table (the
     * structure row included), so both editors read the same.
     */
    void couplingLabelsComeFromOneTable()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter j(e, QStringLiteral("J1"));
        SWMMOutfallPropertyAdapter o(e, QStringLiteral("O1"));
        QCOMPARE(j.displayLabelFor(QStringLiteral("couplingType")),
                 nodecoupling2d::typeColumnLabel());
        for (const auto &key : nodecoupling2d::paramKeys()) {
            const QString property = SWMMNodePropertyAdapter::couplingPropertyFor(key);
            QVERIFY2(!property.isEmpty(), qPrintable(key));
            QCOMPARE(SWMMNodePropertyAdapter::couplingKeyFor(property), key);
            const bool outfall = key == "SPREAD" || key == "TAILWATER_RELAX";
            const auto &adapter = outfall ? static_cast<SWMMNodePropertyAdapter &>(o)
                                          : static_cast<SWMMNodePropertyAdapter &>(j);
            QVERIFY2(adapter.metaObject()->indexOfProperty(property.toLatin1().constData()) >= 0,
                     qPrintable(property));
            const QString label = adapter.displayLabelFor(property);
            QVERIFY2(label.startsWith(nodecoupling2d::keyLabel(key)), qPrintable(label));
            QVERIFY2(!nodecoupling2d::keyLabel(key).isEmpty(), qPrintable(key));
        }
        QVERIFY(SWMMNodePropertyAdapter::couplingPropertyFor(QStringLiteral("BOGUS")).isEmpty());
        QVERIFY(SWMMNodePropertyAdapter::couplingKeyFor(QStringLiteral("maxDepth")).isEmpty());
        // Length and area rows carry the unit the adapter passes; the table passes none.
        QCOMPARE(nodecoupling2d::keyLabel(QStringLiteral("D"), QStringLiteral("m"),
                                          QStringLiteral("m²")),
                 QStringLiteral("2D Manhole Diameter (m)"));
        QCOMPARE(nodecoupling2d::keyLabel(QStringLiteral("AREA"), QStringLiteral("m"),
                                          QStringLiteral("m²")),
                 QStringLiteral("2D Opening Area (m²)"));
        QCOMPARE(nodecoupling2d::keyLabel(QStringLiteral("AREA")),
                 QStringLiteral("2D Opening Area"));
        QCOMPARE(nodecoupling2d::keyLabel(QStringLiteral("CW")),
                 QStringLiteral("2D Free-Weir Coeff. (Cw)"));
        swmm_engine_destroy(e);
    }

    /**
     * @brief Pin the contextual rule: MANHOLE takes the diameter, GRATE/CURB/OPEN the
     * perimeter and area, every exchange structure the chamber/lid/exchange keys, OUTFALL
     * the spread and (non-FREE) relaxation, NONE nothing.
     */
    void couplingKeyApplicabilityFollowsTheStructure()
    {
        using namespace nodecoupling2d;
        const QStringList exchange = {"CHAMBER_AREA", "LID_OPEN_FRACTION",
                                      "CREST",        "LAW",
                                      "COEFFS",       "CW",
                                      "CSW",          "COI",
                                      "COO",          "H_EPS"};
        for (const auto &key : exchange) {
            for (int type : {Manhole, Grate, Curb, Open})
                QVERIFY2(keyApplies(type, key), qPrintable(key));
            QVERIFY2(!keyApplies(Outfall, key), qPrintable(key));
            QVERIFY2(!keyApplies(None, key), qPrintable(key));
        }
        QVERIFY(keyApplies(Manhole, "D"));
        QVERIFY(!keyApplies(Manhole, "PERIMETER"));
        QVERIFY(!keyApplies(Manhole, "AREA"));
        for (int type : {Grate, Curb, Open}) {
            QVERIFY(!keyApplies(type, "D"));
            QVERIFY(keyApplies(type, "PERIMETER"));
            QVERIFY(keyApplies(type, "AREA"));
            QVERIFY(!keyApplies(type, "SPREAD"));
            QVERIFY(!keyApplies(type, "TAILWATER_RELAX"));
        }
        QVERIFY(!keyApplies(Manhole, "SPREAD"));
        QVERIFY(keyApplies(Outfall, "SPREAD"));
        QVERIFY(keyApplies(Outfall, "SPREAD", true));
        QVERIFY(keyApplies(Outfall, "TAILWATER_RELAX", false));
        QVERIFY(!keyApplies(Outfall, "TAILWATER_RELAX", true));
        QVERIFY(!keyApplies(Outfall, "D"));
        QVERIFY(!keyApplies(None, "D"));
        QVERIFY(!keyApplies(Manhole, "BOGUS"));
        QVERIFY(!keyApplies(99, "D"));
    }

    // ====================================================================
    // Scalar regression (Slice Z.5.3 contract — unchanged in DB)
    // ====================================================================

    /**
     *
     * @brief Require initial invert/max-depth reads and surcharge/ponded-area edits to round-trip
     * in the editing state.
     * Does not assert initial-depth mutation or initialize hydraulic topology.
     *
     */
    void junctionScalarRoundTrip()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);

        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));
        QCOMPARE(a.invertElev(), 100.0);
        QCOMPARE(a.maxDepth(), 5.0);

        // Check surcharge and ponding in BUILDING state; initial depth is not tested here.
        a.setSurchargeDepth(2.0);
        a.setPondedArea(150.0);
        QCOMPARE(a.surchargeDepth(), 2.0);
        QCOMPARE(a.pondedArea(), 150.0);

        swmm_engine_destroy(e);
    }

    // ====================================================================
    // Coordinates — read direct, write via signal (no in-adapter write)
    // ====================================================================

    /**
     *
     * @brief Require adapter X/Y reads to equal the engine-authored fixture coordinates.
     *
     */
    void coordReadHitsEngine()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));
        QCOMPARE(a.xCoord(), 10.0);
        QCOMPARE(a.yCoord(), 20.0);
        swmm_engine_destroy(e);
    }

    /**
     *
     * @brief Require an X edit to emit its requested X with cached Y while retaining unchanged
     * raw engine coordinates.
     *
     */
    void setXCoordEmitsRequestWithCurrentY()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));

        QSignalSpy spy(&a, &SWMMNodePropertyAdapter::coordChangeRequested);
        a.setXCoord(99.0);
        QCOMPARE(spy.count(), 1);
        const auto args = spy.takeFirst();
        QCOMPARE(args.at(0).toDouble(), 99.0);
        QCOMPARE(args.at(1).toDouble(), 20.0); // Y preserved from cache.

        // The adapter intentionally does NOT touch the engine — the
        // request is the contract; PropertiesPanel routes it through
        // applyNodeMove. Verify the engine state is still the original.
        const int idx = swmm_node_index(e, "J1");
        double x = 0, y = 0;
        swmm_spatial_get_node_coord(e, idx, &x, &y);
        QCOMPARE(x, 10.0);
        QCOMPARE(y, 20.0);

        swmm_engine_destroy(e);
    }

    /**
     *
     * @brief Require a Y edit to emit cached X with the requested Y.
     *
     */
    void setYCoordEmitsRequestWithCurrentX()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));

        QSignalSpy spy(&a, &SWMMNodePropertyAdapter::coordChangeRequested);
        a.setYCoord(-7.5);
        QCOMPARE(spy.count(), 1);
        const auto args = spy.takeFirst();
        QCOMPARE(args.at(0).toDouble(), 10.0);
        QCOMPARE(args.at(1).toDouble(), -7.5);

        swmm_engine_destroy(e);
    }

    /**
     *
     * @brief Require unchanged X/Y writes to emit no coordinate-move request.
     *
     */
    void coordWriteWithSameValueIsNoop()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));

        QSignalSpy spy(&a, &SWMMNodePropertyAdapter::coordChangeRequested);
        a.setXCoord(10.0); // identical to current X.
        a.setYCoord(20.0); // identical to current Y.
        QCOMPARE(spy.count(), 0);

        swmm_engine_destroy(e);
    }

    // ====================================================================
    // Read-only summary block (Slice DB)
    // ====================================================================

    /**
     *
     * @brief Require all four node statistics and unresolved topology degree to read zero before
     * a run.
     * This case does not assert crown elevation or full volume.
     *
     */
    void summaryBlockReadsZeroBeforeRun()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));

        // No simulation or topology initialization: statistics and degree stay zero.
        QCOMPARE(a.statMaxDepth(), 0.0);
        QCOMPARE(a.statMaxOverflow(), 0.0);
        QCOMPARE(a.statVolFlooded(), 0.0);
        QCOMPARE(a.statTimeFlooded(), 0.0);
        QCOMPARE(a.degree(), 0);

        swmm_engine_destroy(e);
    }

    /**
     *
     * @brief Require the uninitialized editing fixture degree getter to return zero; does not
     * assert a post-initialization link count.
     *
     */
    void degreeReadableViaGetter()
    {
        // Pre-`swmm_engine_initialize`, `nodes.degree[]` is zero — the
        // engine populates it during topology resolution. We only verify
        // the adapter routes through the getter; the value contract is
        // engine-owned. After `_initialize`, degree reflects attached
        // link count; the GUI never hand-rolls a count.
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));
        QCOMPARE(a.degree(), 0);
        swmm_engine_destroy(e);
    }

    /**
     *
     * @brief Require summary/statistic meta-properties to be read-only and scalar/coordinate
     * editing properties to advertise writable setters.
     *
     */
    void summaryBlockIsReadOnlyViaMetaObject()
    {
        // Catches a regression where someone adds a WRITE to the Q_PROPERTY
        // — the contract is that the summary fields are display-only.
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));

        const auto *mo = a.metaObject();
        const QStringList readOnlyProps = {
            QStringLiteral("crownElev"),       QStringLiteral("fullVolume"),
            QStringLiteral("degree"),          QStringLiteral("statMaxDepth"),
            QStringLiteral("statMaxOverflow"), QStringLiteral("statVolFlooded"),
            QStringLiteral("statTimeFlooded"),
        };
        for (const QString &name : readOnlyProps) {
            const int idx = mo->indexOfProperty(name.toUtf8().constData());
            QVERIFY2(idx >= 0, qPrintable(name));
            QVERIFY2(!mo->property(idx).isWritable(),
                     qPrintable(QStringLiteral("expected %1 read-only").arg(name)));
        }

        // Conversely, the editable ones MUST advertise writability so
        // QPropertyModel renders an editor.
        const QStringList editableProps = {
            QStringLiteral("invertElev"),   QStringLiteral("maxDepth"),
            QStringLiteral("initialDepth"), QStringLiteral("surchargeDepth"),
            QStringLiteral("pondedArea"),   QStringLiteral("xCoord"),
            QStringLiteral("yCoord"),
        };
        for (const QString &name : editableProps) {
            const int idx = mo->indexOfProperty(name.toUtf8().constData());
            QVERIFY2(idx >= 0, qPrintable(name));
            QVERIFY2(mo->property(idx).isWritable(),
                     qPrintable(QStringLiteral("expected %1 writable").arg(name)));
        }

        swmm_engine_destroy(e);
    }

    // ====================================================================
    // Virtual junction — the one editable depth is the rendering rim
    // ====================================================================

    /*! A virtual junction's max depth is derived (always the shared pipe
     *  crown), so the adapter exposes no `maxDepth` editor. What it does
     *  expose is `rimDepth` — the optional [VIRTUAL_JUNCTIONS] MaxDepth that
     *  says where the ground surface is drawn. */
    /**
     *
     * @brief Require virtual junctions to expose writable display rim depth without ordinary
     * hydraulic depth/ponding editors.
     * Checks 4.5 round-trip, zero clearing and a Display label; no hydraulic run.
     *
     */
    void virtualJunctionExposesWritableRimDepthOnly()
    {
        SWMM_Engine e = buildVirtualJunctionFixture();
        QVERIFY(e);

        SWMMVirtualJunctionPropertyAdapter a(e, QStringLiteral("MID"));
        const auto *mo = a.metaObject();

        const int rimIdx = mo->indexOfProperty("rimDepth");
        QVERIFY2(rimIdx >= 0, "virtual junction must expose rimDepth");
        QVERIFY2(mo->property(rimIdx).isWritable(), "rimDepth must be editable");

        // The hydraulic depth fields stay off this adapter entirely.
        for (const char *absent : {"maxDepth", "surchargeDepth", "pondedArea"})
            QVERIFY2(mo->indexOfProperty(absent) < 0, absent);

        // Round-trip through the engine.
        a.setRimDepth(4.5);
        QCOMPARE(a.rimDepth(), 4.5);
        double engineRim = 0.0;
        QCOMPARE(swmm_node_get_rim_depth(e, swmm_node_index(e, "MID"), &engineRim), 0);
        QCOMPARE(engineRim, 4.5);

        // 0 clears it back to "unset" (renderers fall back to the crown).
        a.setRimDepth(0.0);
        QCOMPARE(a.rimDepth(), 0.0);

        // The label must say the value is for display, since the property
        // browser has nowhere else to put that.
        const QString label = a.displayLabelFor(QStringLiteral("rimDepth"));
        QVERIFY(!label.isEmpty());
        QVERIFY2(label.contains(QStringLiteral("Display")), qPrintable(label));

        swmm_engine_destroy(e);
    }

    // ====================================================================
    // Display labels — verifies new key names map to non-empty strings
    // ====================================================================

    /**
     *
     * @brief Require coordinate, summary, statistic and compound-editor keys to resolve to
     * nonempty labels.
     *
     */
    void displayLabelsCoverNewKeys()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));

        const QStringList keys = {
            QStringLiteral("xCoord"),
            QStringLiteral("yCoord"),
            QStringLiteral("crownElev"),
            QStringLiteral("fullVolume"),
            QStringLiteral("degree"),
            QStringLiteral("statMaxDepth"),
            QStringLiteral("statMaxOverflow"),
            QStringLiteral("statVolFlooded"),
            QStringLiteral("statTimeFlooded"),
            // Slice DB.2 — compound editor keys.
            QStringLiteral("inflows"),
            QStringLiteral("dwf"),
            QStringLiteral("rdii"),
            QStringLiteral("treatment"),
            // AQUIFER_GROUNDWATER_EXCHANGE G5 — node-side navigation row.
            QStringLiteral("groundwaterSources"),
        };
        for (const QString &k : keys) {
            const QString label = a.displayLabelFor(k);
            QVERIFY2(!label.isEmpty(), qPrintable(k));
        }

        swmm_engine_destroy(e);
    }

    // ====================================================================
    // Slice DB.2 — compound editor refs
    // ====================================================================

    /**
     *
     * @brief Require each compound editor ref to carry the borrowed engine, J1 identity, expected
     * editor kind and nonempty live summary.
     *
     */
    void compoundRefsCarryEngineAndNodeName()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));

        const auto refs = std::array{
            std::pair{a.inflowsRef(), NodeCompoundEditRef::Inflows},
            std::pair{a.dwfRef(), NodeCompoundEditRef::Dwf},
            std::pair{a.rdiiRef(), NodeCompoundEditRef::Rdii},
            std::pair{a.treatmentRef(), NodeCompoundEditRef::Treatment},
            std::pair{a.groundwaterSourcesRef(), NodeCompoundEditRef::GroundwaterSources},
        };
        for (const auto &[ref, expectedKind] : refs) {
            QCOMPARE(ref.engine, e);
            QCOMPARE(ref.nodeName, QStringLiteral("J1"));
            QCOMPARE(ref.kind, expectedKind);
            // Summary is computed live; for an empty fixture every
            // count-based summary should be the "(none)" or "engine
            // API pending" sentinel — non-empty in either case.
            QVERIFY(!ref.summary.isEmpty());
        }

        swmm_engine_destroy(e);
    }

    /**
     *
     * @brief Require junction/outfall/storage/divider/virtual adapter metaobjects to expose the
     * common compound editor rows.
     * The local checker borrows an adapter QObject and C-string diagnostic label,
     * recording QtTest failures per missing property; it returns locally on failure.
     * Storage/divider/virtual adapters use J1 for metadata inspection rather than
     * creating matching node-kind engine fixtures.
     *
     */
    void compoundRefsAdvertisedOnAllNodeKinds()
    {
        // Q_PROPERTYs `inflows`, `dwf`, `rdii`, `treatment` must surface
        // on every node subclass — the user wants to reach Inflows /
        // DWF / Treatment from outfalls and storage as well.
        SWMM_Engine e = buildFixture();
        QVERIFY(e);

        const QStringList compoundProps = {
            QStringLiteral("inflows"),
            QStringLiteral("dwf"),
            QStringLiteral("rdii"),
            QStringLiteral("treatment"),
            QStringLiteral("groundwaterSources"),
        };
        auto checkAdvertises = [&](const QObject &a, const char *label) {
            const auto *mo = a.metaObject();
            for (const QString &p : compoundProps) {
                const int idx = mo->indexOfProperty(p.toUtf8().constData());
                QVERIFY2(idx >= 0, qPrintable(QStringLiteral("%1 missing %2").arg(label, p)));
            }
        };
        {
            SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));
            checkAdvertises(a, "Junction");
        }
        {
            SWMMOutfallPropertyAdapter a(e, QStringLiteral("O1"));
            checkAdvertises(a, "Outfall");
        }
        // Storage / Divider would require swmm_node_add(STORAGE/DIVIDER)
        // first — same shape, exercised indirectly via metaObject
        // introspection on a temporary attached to the existing engine.
        {
            SWMMStoragePropertyAdapter a(e, QStringLiteral("J1"));
            checkAdvertises(a, "Storage");
        }
        {
            SWMMDividerPropertyAdapter a(e, QStringLiteral("J1"));
            checkAdvertises(a, "Divider");
        }
        // Virtual junctions accept point laterals (engine plan
        // VJ_LATERAL_INFLOW_PLAN_2026-09-04), so the trimmed adapter must
        // advertise the same four compound rows.
        {
            SWMMVirtualJunctionPropertyAdapter a(e, QStringLiteral("J1"));
            checkAdvertises(a, "VirtualJunction");
        }

        swmm_engine_destroy(e);
    }

    // AQUIFER_GROUNDWATER_EXCHANGE G5 — "from S1, S3" / "(none)" summary.
    /**
     *
     * @brief Require node groundwater-source summary to include S1/S3 with aquifers and exclude
     * S2 lacking one, retaining its navigation kind.
     *
     */
    void groundwaterSourcesSummaryTracksEngine()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));
        QCOMPARE(a.groundwaterSourcesRef().summary, QStringLiteral("(none)"));

        const int j = swmm_node_index(e, "J1");
        swmm_aquifer_add(e, "AQ1");
        const int aq = swmm_aquifer_index(e, "AQ1");
        swmm_subcatch_add(e, "S1");
        swmm_subcatch_add(e, "S2");
        swmm_subcatch_add(e, "S3");
        // S2 points at J1 but has no aquifer → not a source.
        swmm_subcatch_set_gw_node(e, swmm_subcatch_index(e, "S2"), j);
        for (const char *id : {"S1", "S3"}) {
            const int s = swmm_subcatch_index(e, id);
            QCOMPARE(swmm_subcatch_set_aquifer(e, s, aq), SWMM_OK);
            QCOMPARE(swmm_subcatch_set_gw_node(e, s, j), SWMM_OK);
        }
        QCOMPARE(a.groundwaterSourcesRef().summary, QStringLiteral("from S1, S3"));
        QCOMPARE(a.groundwaterSourcesRef().kind, NodeCompoundEditRef::GroundwaterSources);

        swmm_engine_destroy(e);
    }

    // ====================================================================
    // Initial-quality UI round — per-element "Initial Quality" cell
    // ====================================================================

    /**
     *
     * @brief Require the node initial-quality ref to preserve borrowed identity and count only
     * its own authored TSS row.
     * Also checks the property exists on junction/storage adapter metadata.
     *
     */
    void initialQualityRefTracksEngineRows()
    {
        SWMM_Engine e = buildFixture();
        QVERIFY(e);
        QCOMPARE(swmm_pollutant_add(e, "TSS", 0 /*MG/L*/), SWMM_OK);
        const int jIdx = swmm_node_index(e, "J1");
        QVERIFY(jIdx >= 0);

        SWMMJunctionPropertyAdapter a(e, QStringLiteral("J1"));
        auto ref = a.initialQualityRef();
        QCOMPARE(ref.engine, e);
        QCOMPARE(ref.isLink, 0);
        QCOMPARE(ref.elementName, QStringLiteral("J1"));
        QCOMPARE(ref.summary, QStringLiteral("(none)"));

        // A row on ANOTHER node must not leak into J1's summary.
        const int oIdx = swmm_node_index(e, "O1");
        QCOMPARE(swmm_init_quality_set(e, 0, oIdx, "TSS", 3.0), SWMM_OK);
        QCOMPARE(a.initialQualityRef().summary, QStringLiteral("(none)"));

        QCOMPARE(swmm_init_quality_set(e, 0, jIdx, "TSS", 12.5), SWMM_OK);
        QCOMPARE(a.initialQualityRef().summary, QStringLiteral("1 set"));

        // The Q_PROPERTY surfaces on the node kinds that carry quality
        // state (virtual junctions stay minimal by design).
        QVERIFY(a.metaObject()->indexOfProperty("initialQuality") >= 0);
        {
            SWMMStoragePropertyAdapter s(e, QStringLiteral("J1"));
            QVERIFY(s.metaObject()->indexOfProperty("initialQuality") >= 0);
        }

        swmm_engine_destroy(e);
    }

    // ====================================================================
    // Slice AG.4 — storage-unit geometry (functional + tabular)
    // ====================================================================

    // A storage unit (S1) plus one [STORAGE]-type curve (SC1) so both the
    // functional and tabular paths have something to bind to.
    /**
     *
     * @brief Allocate storage S1 and a two-point storage curve SC1.
     * @return Owned editing engine or nullptr on allocation failure. Adds authored
     * curve points (depth,area) (0,100)/(5,400) without assigning the curve; setup
     * statuses are unchecked and physical units follow the engine project convention.
     *
     */
    SWMM_Engine buildStorageFixture()
    {
        SWMM_Engine e = swmm_engine_new();
        if (!e)
            return nullptr;
        swmm_node_add(e, "S1", 2);   // 2 = Storage
        swmm_curve_add(e, "SC1", 1); // 1 = CURVE_STORAGE
        const int ci = swmm_table_index(e, "SC1");
        swmm_table_add_point(e, ci, 0.0, 100.0);
        swmm_table_add_point(e, ci, 5.0, 400.0);
        return e;
    }

    /**
     *
     * @brief Require functional storage A/B/C edits to retain independent terms and match the raw
     * engine triple.
     *
     */
    void storageFunctionalRoundTrip()
    {
        SWMM_Engine e = buildStorageFixture();
        QVERIFY(e);
        SWMMStoragePropertyAdapter a(e, QStringLiteral("S1"));

        // No curve assigned → functional form by default.
        QCOMPARE(a.storageShape(), SWMMNodePropertyAdapter::Functional);

        // Each coefficient setter edits one term of the engine's atomic
        // (A,B,C) triple without clobbering the others.
        a.setStorageCoeffA(1500.0);
        a.setStorageExpB(0.5);
        a.setStorageConstC(250.0);
        QCOMPARE(a.storageCoeffA(), 1500.0);
        QCOMPARE(a.storageExpB(), 0.5);
        QCOMPARE(a.storageConstC(), 250.0);

        // Mirror the read against the raw engine triple.
        const int idx = swmm_node_index(e, "S1");
        double av = 0, bv = 0, cv = 0;
        swmm_node_get_storage_functional(e, idx, &av, &bv, &cv);
        QCOMPARE(av, 1500.0);
        QCOMPARE(bv, 0.5);
        QCOMPARE(cv, 250.0);

        swmm_engine_destroy(e);
    }

    /**
     *
     * @brief Require assigning/clearing storage curve refs and Functional/Tabular switching to
     * keep engine curve binding coherent.
     *
     */
    void storageTabularRoundTripAndShapeSwitch()
    {
        SWMM_Engine e = buildStorageFixture();
        QVERIFY(e);
        SWMMStoragePropertyAdapter a(e, QStringLiteral("S1"));

        // Assign the curve by name through the picker ref → TABULAR.
        DataObjectRef r = a.storageCurveRef();
        r.currentName = QStringLiteral("SC1");
        a.setStorageCurveRef(r);
        QCOMPARE(a.storageShape(), SWMMNodePropertyAdapter::Tabular);
        QCOMPARE(a.storageCurveRef().currentName, QStringLiteral("SC1"));

        const int idx = swmm_node_index(e, "S1");
        int curveIdx = -1;
        swmm_node_get_storage_curve(e, idx, &curveIdx);
        QCOMPARE(curveIdx, swmm_table_index(e, "SC1"));

        // Switching the shape back to FUNCTIONAL detaches the curve.
        a.setStorageShape(SWMMNodePropertyAdapter::Functional);
        QCOMPARE(a.storageShape(), SWMMNodePropertyAdapter::Functional);
        QVERIFY(a.storageCurveRef().currentName.isEmpty());

        // setStorageShape(Tabular) re-binds the first storage curve when
        // none is currently assigned.
        a.setStorageShape(SWMMNodePropertyAdapter::Tabular);
        QCOMPARE(a.storageShape(), SWMMNodePropertyAdapter::Tabular);
        QCOMPARE(a.storageCurveRef().currentName, QStringLiteral("SC1"));

        // Clearing the curve ref (empty name) also reverts to FUNCTIONAL.
        DataObjectRef empty = a.storageCurveRef();
        empty.currentName.clear();
        a.setStorageCurveRef(empty);
        QCOMPARE(a.storageShape(), SWMMNodePropertyAdapter::Functional);

        swmm_engine_destroy(e);
    }

    // The four geometric shapes (CYLINDRICAL / CONICAL / PARABOLIC / PYRAMIDAL).
    // These are curve-less but NOT power-law functional, which is precisely what the
    // old "shape = (curve >= 0) ? Tabular : Functional" inference could not express —
    // the adapter now reads the engine's real shape field.
    /**
     *
     * @brief Require cylindrical/conical/paraboloid/pyramidal shape dimensions to round-trip and
     * produce nonzero curve-less area coefficients.
     * Checks pyramidal dimensions 30/20/2.5 derive exact coefficients 250/25/600.
     *
     */
    void storageGeometricShapeRoundTrip()
    {
        SWMM_Engine e = buildStorageFixture();
        QVERIFY(e);
        SWMMStoragePropertyAdapter a(e, QStringLiteral("S1"));
        const int idx = swmm_node_index(e, "S1");

        struct Case {
            SWMMNodePropertyAdapter::StorageShape shape;
            double p1, p2, p3;
        };
        const QVector<Case> cases = {
            {SWMMNodePropertyAdapter::Cylindrical, 30.0, 20.0, 0.0},
            {SWMMNodePropertyAdapter::Conical, 30.0, 20.0, 2.5},
            {SWMMNodePropertyAdapter::Paraboloid, 30.0, 20.0, 8.0},
            {SWMMNodePropertyAdapter::Pyramidal, 30.0, 20.0, 2.5},
        };

        for (const Case &c : cases) {
            a.setStorageShape(c.shape);
            QCOMPARE(a.storageShape(), c.shape);

            a.setStorageParam1(c.p1);
            a.setStorageParam2(c.p2);
            a.setStorageParam3(c.p3);
            QCOMPARE(a.storageParam1(), c.p1);
            QCOMPARE(a.storageParam2(), c.p2);
            QCOMPARE(a.storageParam3(), c.p3);

            // The engine must have derived its area coefficients from the dimensions —
            // if it hadn't, the node would route as a zero-area storage.
            double av = 0, bv = 0, cv = 0;
            QCOMPARE(swmm_node_get_storage_functional(e, idx, &av, &bv, &cv), SWMM_OK);
            QVERIFY2(av != 0.0 || bv != 0.0 || cv != 0.0,
                     "shape dimensions did not produce area coefficients");

            // A geometric shape is never tabulated.
            int curveIdx = 0;
            QCOMPARE(swmm_node_get_storage_curve(e, idx, &curveIdx), SWMM_OK);
            QCOMPARE(curveIdx, -1);
        }

        // Pyramidal: L=30, W=20, Z=2.5 → a=2(L+W)Z=250, b=4Z²=25, c=L·W=600.
        a.setStorageShape(SWMMNodePropertyAdapter::Pyramidal);
        a.setStorageParam1(30.0);
        a.setStorageParam2(20.0);
        a.setStorageParam3(2.5);
        double av = 0, bv = 0, cv = 0;
        swmm_node_get_storage_functional(e, idx, &av, &bv, &cv);
        QCOMPARE(av, 250.0);
        QCOMPARE(bv, 25.0);
        QCOMPARE(cv, 600.0);

        swmm_engine_destroy(e);
    }

    // A rejected dimension must leave the node on its last valid geometry rather
    // than half-writing it (the engine validates before it mutates).
    /**
     *
     * @brief Require zero pyramidal length and zero paraboloid height to refuse while retaining
     * the last valid dimensions.
     *
     */
    void storageGeometryRejectsInvalidDimensions()
    {
        SWMM_Engine e = buildStorageFixture();
        QVERIFY(e);
        SWMMStoragePropertyAdapter a(e, QStringLiteral("S1"));

        a.setStorageShape(SWMMNodePropertyAdapter::Pyramidal);
        a.setStorageParam1(30.0);
        a.setStorageParam2(20.0);
        a.setStorageParam3(2.5);

        a.setStorageParam1(0.0); // L must be > 0 → rejected
        QCOMPARE(a.storageParam1(), 30.0);

        a.setStorageShape(SWMMNodePropertyAdapter::Paraboloid);
        a.setStorageParam3(0.0); // height divides → rejected
        QCOMPARE(a.storageParam3(), 2.5);

        swmm_engine_destroy(e);
    }

    // Switching away from a geometric shape and back must not leave the node
    // wedged as "shape says PYRAMIDAL but a curve is attached".
    /**
     *
     * @brief Require Conical-to-Tabular-to-Functional-to-Conical switching to attach/detach
     * curves and retain geometric dimensions.
     *
     */
    void storageShapeSwitchesAreCoherent()
    {
        SWMM_Engine e = buildStorageFixture();
        QVERIFY(e);
        SWMMStoragePropertyAdapter a(e, QStringLiteral("S1"));
        const int idx = swmm_node_index(e, "S1");

        a.setStorageShape(SWMMNodePropertyAdapter::Conical);
        a.setStorageParam1(30.0);
        a.setStorageParam2(20.0);
        a.setStorageParam3(2.5);

        // → Tabular: binds the fixture's storage curve.
        a.setStorageShape(SWMMNodePropertyAdapter::Tabular);
        QCOMPARE(a.storageShape(), SWMMNodePropertyAdapter::Tabular);
        int curveIdx = -1;
        swmm_node_get_storage_curve(e, idx, &curveIdx);
        QVERIFY(curveIdx >= 0);

        // → Functional: detaches the curve.
        a.setStorageShape(SWMMNodePropertyAdapter::Functional);
        QCOMPARE(a.storageShape(), SWMMNodePropertyAdapter::Functional);
        swmm_node_get_storage_curve(e, idx, &curveIdx);
        QCOMPARE(curveIdx, -1);

        // → back to Conical: the dimensions survived the round trip, and the engine
        //   re-derived the coefficients from them.
        a.setStorageShape(SWMMNodePropertyAdapter::Conical);
        QCOMPARE(a.storageParam1(), 30.0);
        QCOMPARE(a.storageParam3(), 2.5);
        double av = 0, bv = 0, cv = 0;
        swmm_node_get_storage_functional(e, idx, &av, &bv, &cv);
        QVERIFY(cv > 0.0); // π·A·B

        swmm_engine_destroy(e);
    }

    // Writing functional coefficients on a node that was geometric must snap it back
    // to FUNCTIONAL — otherwise the solver would read the power-law A/B/C as a cone's
    // quadratic coefficients.
    /**
     *
     * @brief Require writing functional coefficient A on a pyramidal storage to switch its shape
     * back to Functional.
     *
     */
    void storageFunctionalWriteClearsGeometricShape()
    {
        SWMM_Engine e = buildStorageFixture();
        QVERIFY(e);
        SWMMStoragePropertyAdapter a(e, QStringLiteral("S1"));

        a.setStorageShape(SWMMNodePropertyAdapter::Pyramidal);
        a.setStorageParam1(30.0);
        a.setStorageParam2(20.0);
        a.setStorageParam3(2.5);
        QCOMPARE(a.storageShape(), SWMMNodePropertyAdapter::Pyramidal);

        a.setStorageCoeffA(1500.0);
        QCOMPARE(a.storageShape(), SWMMNodePropertyAdapter::Functional);

        swmm_engine_destroy(e);
    }

    /**
     *
     * @brief Require every storage shape/curve/coefficient/dimension meta-property to be present,
     * writable and labeled.
     *
     */
    void storageGeometryPropsWritableViaMetaObject()
    {
        SWMM_Engine e = buildStorageFixture();
        QVERIFY(e);
        SWMMStoragePropertyAdapter a(e, QStringLiteral("S1"));

        const auto *mo = a.metaObject();
        const QStringList writableProps = {
            QStringLiteral("storageShape"),  QStringLiteral("storageCurve"),
            QStringLiteral("storageCoeffA"), QStringLiteral("storageExpB"),
            QStringLiteral("storageConstC"), QStringLiteral("storageParam1"),
            QStringLiteral("storageParam2"), QStringLiteral("storageParam3"),
        };
        for (const QString &name : writableProps) {
            const int idx = mo->indexOfProperty(name.toUtf8().constData());
            QVERIFY2(idx >= 0, qPrintable(name));
            QVERIFY2(mo->property(idx).isWritable(),
                     qPrintable(QStringLiteral("expected %1 writable").arg(name)));
            QVERIFY2(!a.displayLabelFor(name).isEmpty(), qPrintable(name));
        }

        swmm_engine_destroy(e);
    }
};

QTEST_MAIN(TestNodePropertyAdapter)
#include "test_nodepropertyadapter.moc"
