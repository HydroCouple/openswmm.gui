/**
 * @file      maptoolsmodel.cpp
 * @brief     Shared state of the map tool wheel: which tools it shows and where it sits.
 *
 * @author    Caleb Buahin <caleb.buahin@gmail.com>
 * @copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
 * @license   GPL-3.0-or-later
 */

#include "ui/models/maptoolsmodel.h"

#include <QAction>
#include <QSettings>

#include <algorithm>

namespace openswmmvis::ui
{

namespace
{
const char kSettingsGroup[] = "SWMMVis::MapTools";
} // namespace

MapToolsModel::MapToolsModel(QObject *parent) : QObject(parent)
{
    QSettings settings;
    settings.beginGroup(QLatin1String(kSettingsGroup));
    mVisible = settings.value(QStringLiteral("Visible"), true).toBool();
    const QPointF fallback = defaultPosition();
    mPosition.setX(
        std::clamp(settings.value(QStringLiteral("X"), fallback.x()).toDouble(), 0.0, 1.0));
    mPosition.setY(
        std::clamp(settings.value(QStringLiteral("Y"), fallback.y()).toDouble(), 0.0, 1.0));
    settings.endGroup();
}

void MapToolsModel::setCoreTools(const QList<MapToolEntry> &tools)
{
    mCore = tools;
    emit toolsChanged();
}

void MapToolsModel::setContextTools(const QString &context, const QList<MapToolEntry> &tools,
                                    const QString &title)
{
    mContextTools.insert(context, tools);
    mContextTitles.insert(context, title);
    if (context == mContext)
        emit toolsChanged();
}

QList<QAction *> MapToolsModel::allActions() const
{
    QList<QAction *> out;
    const auto add = [&out](const QList<MapToolEntry> &entries) {
        for (const MapToolEntry &entry : entries)
            for (QAction *action : entry.actions)
                if (action && !out.contains(action))
                    out.append(action);
    };
    add(mCore);
    for (auto it = mContextTools.cbegin(); it != mContextTools.cend(); ++it)
        add(it.value());
    return out;
}

QAction *MapToolsModel::currentTool() const
{
    return mCurrentTool;
}

void MapToolsModel::setCurrentTool(QAction *tool)
{
    if (mCurrentTool == tool)
        return;
    mCurrentTool = tool;
    emit currentToolChanged();
}

void MapToolsModel::setContext(const QString &context)
{
    if (context == mContext)
        return;
    const bool sameTools = mContextTools.value(context).isEmpty() && contextTools().isEmpty();
    mContext = context;
    if (!sameTools)
        emit toolsChanged();
}

void MapToolsModel::setVisible(bool visible)
{
    if (visible == mVisible)
        return;
    mVisible = visible;
    save();
    emit visibleChanged(visible);
}

void MapToolsModel::setPosition(const QPointF &fractions)
{
    const QPointF next(std::clamp(fractions.x(), 0.0, 1.0), std::clamp(fractions.y(), 0.0, 1.0));
    if (qFuzzyCompare(next.x() + 1.0, mPosition.x() + 1.0) &&
        qFuzzyCompare(next.y() + 1.0, mPosition.y() + 1.0))
        return;
    mPosition = next;
    save();
    emit positionChanged();
}

void MapToolsModel::save() const
{
    QSettings settings;
    settings.beginGroup(QLatin1String(kSettingsGroup));
    settings.setValue(QStringLiteral("Visible"), mVisible);
    settings.setValue(QStringLiteral("X"), mPosition.x());
    settings.setValue(QStringLiteral("Y"), mPosition.y());
    settings.endGroup();
}

} // namespace openswmmvis::ui
