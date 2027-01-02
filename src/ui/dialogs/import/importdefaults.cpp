/**
 * @file      importdefaults.cpp
 * @brief     FEATURE_LAYER_TO_SWMM_IMPORT — the bindings a mapping starts from: Preferences →
 *            Object Defaults values and derived-value flags for each import row.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "ui/dialogs/import/importdefaults.h"

#include "map/objectdefaultsapplier.h"

#include <QVariant>

namespace openswmmvis::import
{

QVector<AttributeBinding> prefilledBindings(TargetKind kind,
                                            const PreferencesManager::ObjectDefaults &d, bool si,
                                            bool hasTerrain,
                                            const QHash<int, QString> &firstObjectByRefKind)
{
    QVector<AttributeBinding> out;
    const auto set = [&out](const char *key, const QVariant &value, bool derive = false) {
        AttributeBinding b;
        b.targetKey = QLatin1String(key);
        b.defaultValue = value;
        b.derive = derive;
        out.append(b);
    };
    const auto setRef = [&](const char *key, int refKind) {
        const auto it = firstObjectByRefKind.constFind(refKind);
        if (it != firstObjectByRefKind.constEnd() && !it.value().isEmpty())
            set(key, it.value());
    };
    const auto flag = [](bool on) { return QVariant(on ? 1 : 0); };

    switch (kind) {
    case TargetKind::Junction:
        set("invertElev", 0.0, hasTerrain);
        set("maxDepth", d.junctionMaxDepth, hasTerrain);
        set("initialDepth", d.junctionInitDepth);
        set("surchargeDepth", d.junctionSurDepth);
        set("storageArea", d.junctionStorageArea);
        set("pondedArea", d.junctionPondedArea);
        break;

    case TargetKind::Outfall:
        set("invertElev", 0.0, hasTerrain);
        set("outfallType", ObjectDefaultsApplier::outfallTypeCode(d.outfallType));
        set("outfallStage", 0.0);
        setRef("outfallTidalCurve", kRefTidalCurve);
        setRef("outfallTimeseries", kRefTimeSeries);
        set("flapGate", flag(d.outfallFlapGate));
        break;

    case TargetKind::Storage:
        set("invertElev", 0.0, hasTerrain);
        set("maxDepth", d.storageMaxDepth, hasTerrain);
        set("storageShape", 1); // FUNCTIONAL, as the creation defaults write it
        setRef("storageCurve", kRefStorageCurve);
        set("storageCoeffA", d.storageFuncCoeff);
        set("storageExpB", d.storageFuncExponent);
        set("storageConstC", d.storageFuncConstant);
        set("seepRate", d.storageSeepRate);
        break;

    case TargetKind::Divider:
        set("invertElev", 0.0, hasTerrain);
        set("maxDepth", 0.0, hasTerrain);
        set("dividerType", ObjectDefaultsApplier::dividerTypeCode(d.dividerType));
        break;

    case TargetKind::RainGage: {
        int rainType = 0; // INTENSITY, decoded as applyGageDefaults does
        if (d.gageRainFormat == QLatin1String("VOLUME"))
            rainType = 1;
        else if (d.gageRainFormat == QLatin1String("CUMULATIVE"))
            rainType = 2;
        set("rainType", rainType);
        set("snowFactor", d.gageSnowCatch);
        set("dataSource", 0); // TIMESERIES
        setRef("seriesName", kRefTimeSeries);
        set("rainUnits", si ? 1 : 0);
        break;
    }

    case TargetKind::Conduit:
        set("length", d.conduitLength, /*derive*/ true);
        set("roughness", d.conduitRoughness);
        set("offsetUp", 0.0, hasTerrain);
        set("offsetDn", 0.0, hasTerrain);
        set("lossInlet", d.conduitLossInlet);
        set("lossOutlet", d.conduitLossOutlet);
        set("barrels", d.conduitBarrels);
        set("flapGate", flag(d.conduitFlapGate));
        set("xsectShape", ObjectDefaultsApplier::xsectShapeCode(d.conduitShape));
        set("geom1", d.conduitGeom1);
        set("geom2", d.conduitGeom2);
        set("geom3", d.conduitGeom3);
        set("geom4", d.conduitGeom4);
        break;

    case TargetKind::Pump:
        set("pumpCurve", QStringLiteral("*")); // the ideal pump, as the creation defaults leave it
        set("initState", flag(d.pumpInitStateOn));
        set("startupDepth", d.pumpStartupDepth);
        set("shutoffDepth", d.pumpShutoffDepth);
        break;

    case TargetKind::Orifice:
        set("orificeType", ObjectDefaultsApplier::orificeTypeCode(d.orificeType));
        set("offset", 0.0);
        set("dischargeCoeff", d.orificeCd);
        set("flapGate", flag(d.orificeFlapGate));
        set("openCloseRate", d.orificeOpenCloseRate);
        set("xsectShape", 0); // CIRCULAR, as the creation defaults write it
        set("geom1", d.orificeGeom1);
        break;

    case TargetKind::Weir:
        set("weirType", ObjectDefaultsApplier::weirTypeCode(d.weirType));
        set("crestHeight", 0.0);
        set("dischargeCoeff", d.weirCd);
        set("endContractions", double(d.weirEndContractions));
        set("flapGate", flag(d.weirFlapGate));
        set("geom1", d.weirGeom1);
        set("geom2", d.weirGeom2);
        break;

    case TargetKind::Outlet:
        set("offset", 0.0);
        set("ratingType", ObjectDefaultsApplier::outletRatingCode(d.outletRatingType));
        set("coefficient", d.outletCoeff);
        set("expon", d.outletExponent);
        setRef("outletCurve", kRefRatingCurve);
        set("flapGate", flag(d.outletFlapGate));
        break;
    }
    return out;
}

} // namespace openswmmvis::import
