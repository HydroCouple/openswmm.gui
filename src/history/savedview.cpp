/**
 * @file      savedview.cpp
 * @brief     The map view a revision keeps (G16).
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @date      2026
 * @license   GPL-3.0-or-later
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 */

#include "history/savedview.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QStringList>

namespace openswmmvis::history
{

namespace
{

const QString kSessions = QStringLiteral("sessions");
const QString kSession = QStringLiteral("session");
const QString kLayer = QStringLiteral("layer");
const QString kCanvas = QStringLiteral("canvas");
const QString kVersion = QStringLiteral("version");

/// The settings root's parts of the view.
const QStringList kRootKeys = {kCanvas, QStringLiteral("basemaps"), QStringLiteral("gisLayers")};

/// The session's parts of the view: the map's layers and overlays.
const QStringList kSessionKeys = {QStringLiteral("meshLayers"),
                                  QStringLiteral("results2DLayers"),
                                  QStringLiteral("resultLayers"),
                                  QStringLiteral("resultLayerSublayers"),
                                  QStringLiteral("resultLayerKindRenderers"),
                                  QStringLiteral("resultLayerDisplay"),
                                  QStringLiteral("particleTraceLayers"),
                                  QStringLiteral("legendOverlay"),
                                  QStringLiteral("timeOverlay")};

/// The model layer's display: draw order, hidden objects, styles and labels. Its CRS, joins and
/// auxiliary storage are data, not the view.
const QStringList kLayerKeys = {QStringLiteral("categoryOrder"), QStringLiteral("objectOrder"),
                                QStringLiteral("hiddenObjects"), QStringLiteral("renderer"),
                                QStringLiteral("kindRenderers"), QStringLiteral("ruleMetadata"),
                                QStringLiteral("labelConfig"),   QStringLiteral("temporal"),
                                QStringLiteral("mask"),          QStringLiteral("diagram")};

/// @p to with each of @p keys as @p from has it: a key @p from lacks is removed.
QJsonObject copied(QJsonObject to, const QJsonObject &from, const QStringList &keys)
{
    for (const QString &key : keys) {
        if (from.contains(key))
            to.insert(key, from.value(key));
        else
            to.remove(key);
    }
    return to;
}

QString tr(const char *text)
{
    return QCoreApplication::translate("SavedView", text);
}

} // namespace

QJsonObject viewOf(const QJsonObject &settings)
{
    const QJsonObject session = settings.value(kSessions).toArray().at(0).toObject();
    QJsonObject sessionView = copied({}, session, kSessionKeys);
    const QJsonObject layer = copied({}, session.value(kLayer).toObject(), kLayerKeys);
    if (!layer.isEmpty())
        sessionView.insert(kLayer, layer);
    QJsonObject view = copied({}, settings, kRootKeys);
    view.insert(kSession, sessionView);
    view.insert(kVersion, 1);
    return view;
}

QJsonObject withView(QJsonObject settings, const QJsonObject &view)
{
    settings = copied(settings, view, kRootKeys);
    QJsonArray sessions = settings.value(kSessions).toArray();
    if (sessions.isEmpty())
        sessions.append(QJsonObject());
    const QJsonObject sessionView = view.value(kSession).toObject();
    QJsonObject session = copied(sessions.at(0).toObject(), sessionView, kSessionKeys);
    const QJsonObject layer =
        copied(session.value(kLayer).toObject(), sessionView.value(kLayer).toObject(), kLayerKeys);
    if (layer.isEmpty())
        session.remove(kLayer);
    else
        session.insert(kLayer, layer);
    sessions.replace(0, session);
    settings.insert(kSessions, sessions);
    return settings;
}

QString viewSummary(const QJsonObject &view)
{
    const QJsonObject canvas = view.value(kCanvas).toObject();
    return viewSummary(int(canvas.value(QStringLiteral("layerOrder")).toArray().size()),
                       view.value(kSession).toObject().value(kLayer).toObject().contains(
                           QStringLiteral("labelConfig")),
                       canvas.contains(QStringLiteral("extent")));
}

QString viewSummary(int layers, bool labels, bool extent)
{
    QString text;
    if (layers == 1) {
        text = labels ? tr("1 layer with its style and labels") : tr("1 layer with its style");
    } else if (layers > 1) {
        text = (labels ? tr("%1 layers with their styles and labels")
                       : tr("%1 layers with their styles"))
                   .arg(layers);
    } else {
        text = labels ? tr("The map’s styles and labels") : tr("The map’s styles");
    }
    if (extent)
        text += tr(", and the map extent");
    return text;
}

} // namespace openswmmvis::history
