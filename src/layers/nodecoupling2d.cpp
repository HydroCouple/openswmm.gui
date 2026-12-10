/**
 * @file      nodecoupling2d.cpp
 * @brief     A node's 1D↔2D coupling structure ([2D_NODE_COUPLING]) as the GUI edits it.
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "layers/nodecoupling2d.h"

#include <openswmm/engine/openswmm_2d.h>
#include <openswmm/engine/openswmm_model.h>
#include <openswmm/engine/openswmm_nodes.h>

#include <QCoreApplication>

namespace nodecoupling2d
{

const QStringList &paramKeys()
{
    static const QStringList keys = {QStringLiteral("D"),
                                     QStringLiteral("PERIMETER"),
                                     QStringLiteral("AREA"),
                                     QStringLiteral("CHAMBER_AREA"),
                                     QStringLiteral("LID_OPEN_FRACTION"),
                                     QStringLiteral("CREST"),
                                     QStringLiteral("COEFFS"),
                                     QStringLiteral("CW"),
                                     QStringLiteral("CSW"),
                                     QStringLiteral("COI"),
                                     QStringLiteral("COO"),
                                     QStringLiteral("LAW"),
                                     QStringLiteral("SPREAD"),
                                     QStringLiteral("TAILWATER_RELAX"),
                                     QStringLiteral("H_EPS"),
                                     QStringLiteral("BLOWOUT_DURATION")};
    return keys;
}

bool keyApplies(int type, const QString &key, bool outfallIsFree, bool weirOrifice)
{
    // Read by the engine only under WEIR_ORIFICE (ExchangeStructure.cpp returns before them).
    static const QStringList weirOrificeOnly = {
        QStringLiteral("D"),     QStringLiteral("PERIMETER"),
        QStringLiteral("AREA"),  QStringLiteral("LID_OPEN_FRACTION"),
        QStringLiteral("CREST"), QStringLiteral("COEFFS"),
        QStringLiteral("CW"),    QStringLiteral("CSW"),
        QStringLiteral("COI"),   QStringLiteral("COO"),
        QStringLiteral("H_EPS")};
    if (!weirOrifice && weirOrificeOnly.contains(key))
        return false;
    switch (type) {
    case Manhole:
        return key != QLatin1String("PERIMETER") && key != QLatin1String("AREA") &&
               key != QLatin1String("SPREAD") && key != QLatin1String("TAILWATER_RELAX") &&
               paramKeys().contains(key);
    case Grate:
    case Curb:
        return key != QLatin1String("D") && key != QLatin1String("SPREAD") &&
               key != QLatin1String("TAILWATER_RELAX") && paramKeys().contains(key);
    case Open:
        // An OPEN structure has no lid to seal, so a blowout duration has no effect on it.
        return key != QLatin1String("D") && key != QLatin1String("SPREAD") &&
               key != QLatin1String("TAILWATER_RELAX") &&
               key != QLatin1String("BLOWOUT_DURATION") && paramKeys().contains(key);
    case Outfall:
        return key == QLatin1String("SPREAD") ||
               (key == QLatin1String("TAILWATER_RELAX") && !outfallIsFree);
    }
    return false;
}

bool weirOrificeLaw(SWMM_Engine engine, const QString &nodeLawToken)
{
    const QString weirOrifice = QStringLiteral("WEIR_ORIFICE");
    if (!nodeLawToken.trimmed().isEmpty())
        return nodeLawToken.trimmed().compare(weirOrifice, Qt::CaseInsensitive) == 0;
    char law[64] = {};
    if (!engine || swmm_options_get_ext(engine, "COUPLING_LAW", law, sizeof(law)) != 0)
        return false;
    return QString::fromUtf8(law).trimmed().compare(weirOrifice, Qt::CaseInsensitive) == 0;
}

QString keyLabel(const QString &key, const QString &lengthUnit, const QString &areaUnit)
{
    auto text = [](const char *label) {
        return QCoreApplication::translate("nodecoupling2d", label);
    };
    auto withUnit = [&](const char *label, const QString &unit) {
        return unit.isEmpty() ? text(label) : text(label) + QStringLiteral(" (%1)").arg(unit);
    };
    if (key == QLatin1String("D"))
        return withUnit("2D Manhole Diameter", lengthUnit);
    if (key == QLatin1String("PERIMETER"))
        return withUnit("2D Weir Perimeter", lengthUnit);
    if (key == QLatin1String("AREA"))
        return withUnit("2D Opening Area", areaUnit);
    if (key == QLatin1String("CHAMBER_AREA"))
        return withUnit("2D Chamber Area", areaUnit);
    if (key == QLatin1String("LID_OPEN_FRACTION"))
        return text("2D Lid Open Fraction");
    if (key == QLatin1String("CREST"))
        return text("2D Crest Policy");
    if (key == QLatin1String("LAW"))
        return text("2D Exchange Law");
    if (key == QLatin1String("COEFFS"))
        return text("2D Coefficient Preset");
    if (key == QLatin1String("CW"))
        return text("2D Free-Weir Coeff. (Cw)");
    if (key == QLatin1String("CSW"))
        return text("2D Submerged-Weir Coeff. (Csw)");
    if (key == QLatin1String("COI"))
        return text("2D Orifice Coeff. In (Coi)");
    if (key == QLatin1String("COO"))
        return text("2D Orifice Coeff. Out (Coo)");
    if (key == QLatin1String("H_EPS"))
        return withUnit("2D Law Regularization Head", lengthUnit);
    if (key == QLatin1String("SPREAD"))
        return withUnit("2D Discharge Spread", lengthUnit);
    if (key == QLatin1String("TAILWATER_RELAX"))
        return text("2D Tailwater Relaxation (s)");
    if (key == QLatin1String("BLOWOUT_DURATION"))
        return text("2D Blowout Duration (h:mm:ss)");
    return {};
}

QString typeColumnLabel()
{
    return QCoreApplication::translate("nodecoupling2d", "2D Coupling Structure");
}

QString typeToken(int type)
{
    switch (type) {
    case None:
        return QStringLiteral("NONE");
    case Manhole:
        return QStringLiteral("MANHOLE");
    case Grate:
        return QStringLiteral("GRATE");
    case Curb:
        return QStringLiteral("CURB");
    case Open:
        return QStringLiteral("OPEN");
    case Outfall:
        return QStringLiteral("OUTFALL");
    }
    return {};
}

QString typeLabel(int type)
{
    switch (type) {
    case None:
        return QCoreApplication::translate("nodecoupling2d", "Not coupleable");
    case Manhole:
        return QCoreApplication::translate("nodecoupling2d", "Manhole");
    case Grate:
        return QCoreApplication::translate("nodecoupling2d", "Grate inlet");
    case Curb:
        return QCoreApplication::translate("nodecoupling2d", "Curb inlet");
    case Open:
        return QCoreApplication::translate("nodecoupling2d", "Open storage");
    case Outfall:
        return QCoreApplication::translate("nodecoupling2d", "Outfall");
    }
    return {};
}

bool read(SWMM_Engine engine, const QString &node, State *out)
{
    if (!engine || !out)
        return false;
    const int idx = swmm_node_index(engine, node.toUtf8().constData());
    if (idx < 0)
        return false;
    State s;
    s.node = node;
    int type = Manhole, authored = 0;
    if (swmm_node_get_2d_coupling_type(engine, idx, &type, &authored) != 0)
        return false;
    s.type = type;
    s.authored = authored != 0;
    for (const QString &key : paramKeys()) {
        char buf[128] = {};
        if (swmm_node_get_2d_coupling_param(engine, idx, key.toUtf8().constData(), buf,
                                            sizeof(buf)) != SWMM_OK)
            return false;
        if (buf[0] != '\0')
            s.params.insert(key, QString::fromUtf8(buf));
    }
    *out = s;
    return true;
}

int defaultType(SWMM_Engine engine, const QString &node)
{
    const int idx = engine ? swmm_node_index(engine, node.toUtf8().constData()) : -1;
    int type = Manhole;
    if (idx >= 0)
        swmm_node_get_2d_coupling_default_type(engine, idx, &type);
    return type;
}

QList<int> allowedTypes(SWMM_Engine engine, const QString &node)
{
    const int idx = engine ? swmm_node_index(engine, node.toUtf8().constData()) : -1;
    int kind = -1;
    if (idx < 0 || swmm_node_get_type(engine, idx, &kind) != 0)
        return {};
    if (kind == SWMM_NODE_OUTFALL)
        return {None, Outfall};
    if (kind == SWMM_NODE_STORAGE)
        return {None, Manhole, Grate, Curb, Open};
    return {None, Manhole, Grate, Curb};
}

bool write(SWMM_Engine engine, const State &s, QString *error)
{
    if (!engine)
        return false;
    QList<QByteArray> keys, values;
    QList<SWMM_NodeCoupling2DParam> params;
    for (auto it = s.params.cbegin(); it != s.params.cend(); ++it) {
        keys << it.key().toUtf8();
        values << it.value().toUtf8();
    }
    for (int i = 0; i < keys.size(); ++i)
        params << SWMM_NodeCoupling2DParam{keys[i].constData(), values[i].constData()};
    const int node = swmm_node_index(engine, s.node.toUtf8().constData());
    const bool ok =
        node >= 0 && swmm_node_replace_2d_coupling(engine, node, s.authored, s.type,
                                                   params.constData(), params.size()) == SWMM_OK;
    if (!ok && error)
        *error = QCoreApplication::translate("nodecoupling2d",
                                             "Invalid complete coupling record for %1.")
                     .arg(s.node);
    return ok;
}

} // namespace nodecoupling2d
